#include "Voice/Ear.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Voice/VoiceLog.h"
#include <atomic>
#if PLATFORM_IOS
#include "IOS/IOSAppDelegate.h"
#endif

THIRD_PARTY_INCLUDES_START
#define FVector FVectorWorkaround // Carbon has a type of this name too
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#if PLATFORM_MAC
#import <CoreAudio/CoreAudio.h>
#endif
#include <mach/mach_time.h>
#undef FVector
THIRD_PARTY_INCLUDES_END

// Unreal compiles this file as Objective-C++ without ARC, so retains and releases are by hand.

static double HostNow() { return [AVAudioTime secondsForHostTime:mach_absolute_time()]; }

#if PLATFORM_IOS
// The iPad chooses the microphone itself. There is one, or none.
using AudioObjectID = uint32;
static constexpr AudioObjectID kAudioObjectUnknown = 0;

namespace Device
{
static AudioObjectID Choose()
{
	AVAudioSession* Session = [AVAudioSession sharedInstance];
	// Unreal sets the session again whenever the app comes back, so it has to know as well.
	[[IOSAppDelegate GetDelegate] SetFeature:EAudioFeature::Playback Active:true];
	[[IOSAppDelegate GetDelegate] SetFeature:EAudioFeature::Record Active:true];
	// Music goes on, on a headset too, as the headset's own microphone is left alone.
	const AVAudioSessionCategoryOptions Options = AVAudioSessionCategoryOptionMixWithOthers | AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionAllowBluetoothA2DP;
	NSError* Error = nil;
	if (![Session.category isEqualToString:AVAudioSessionCategoryPlayAndRecord] || (Session.categoryOptions & Options) != Options)
		[Session setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeDefault options:Options error:&Error];
	if (!Error) [Session setActive:YES error:&Error];
	if (Error) UE_LOG(LogVibeRideVoice, Warning, TEXT("The audio session: %s"), UTF8_TO_TCHAR(Error.localizedDescription.UTF8String));
	return Session.inputAvailable ? 1 : kAudioObjectUnknown;
}
static bool IsBluetooth(AudioObjectID) { return false; }
static FString Name(AudioObjectID)
{
	AVAudioSessionPortDescription* Port = [AVAudioSession sharedInstance].currentRoute.inputs.firstObject;
	return Port ? FString(UTF8_TO_TCHAR(Port.portName.UTF8String)) : FString(TEXT("the microphone"));
}
}
#else
namespace Device
{
static AudioObjectPropertyAddress At(AudioObjectPropertySelector What, AudioObjectPropertyScope Scope = kAudioObjectPropertyScopeGlobal) { return { What, Scope, kAudioObjectPropertyElementMain }; }

static UInt32 Number(AudioObjectID Id, AudioObjectPropertySelector What)
{
	const AudioObjectPropertyAddress Where = At(What);
	UInt32 Out = 0, Size = sizeof(Out);
	return AudioObjectGetPropertyData(Id, &Where, 0, nullptr, &Size, &Out) == noErr ? Out : 0;
}

static bool Hears(AudioObjectID Id)
{
	const AudioObjectPropertyAddress Where = At(kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput);
	UInt32 Size = 0;
	return AudioObjectGetPropertyDataSize(Id, &Where, 0, nullptr, &Size) == noErr && Size > 0;
}

static bool IsBluetooth(AudioObjectID Id)
{
	const UInt32 Kind = Number(Id, kAudioDevicePropertyTransportType);
	return Kind == kAudioDeviceTransportTypeBluetooth || Kind == kAudioDeviceTransportTypeBluetoothLE;
}

static FString Name(AudioObjectID Id)
{
	const AudioObjectPropertyAddress Where = At(kAudioObjectPropertyName);
	CFStringRef Text = nullptr;
	UInt32 Size = sizeof(Text);
	if (AudioObjectGetPropertyData(Id, &Where, 0, nullptr, &Size, &Text) != noErr || !Text) return TEXT("unnamed");
	const FString Out(UTF8_TO_TCHAR(((NSString*)Text).UTF8String));
	CFRelease(Text);
	return Out;
}

/** The default input, unless it is a Bluetooth headset: opening its microphone turns its music into a phone call. */
static AudioObjectID Choose()
{
	const AudioObjectID Default = Number(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultInputDevice);
	if (Default != kAudioObjectUnknown && !IsBluetooth(Default)) return Default;

	const AudioObjectPropertyAddress Where = At(kAudioHardwarePropertyDevices);
	UInt32 Size = 0;
	if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &Where, 0, nullptr, &Size) != noErr) return Default;
	TArray<AudioObjectID> All;
	All.SetNumZeroed(Size / sizeof(AudioObjectID));
	if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &Where, 0, nullptr, &Size, All.GetData()) != noErr) return Default;
	AudioObjectID Wired = kAudioObjectUnknown;
	for (const AudioObjectID Id : All)
	{
		if (!Hears(Id)) continue;
		const UInt32 Kind = Number(Id, kAudioDevicePropertyTransportType);
		if (Kind == kAudioDeviceTransportTypeBuiltIn) return Id;
		if (Kind == kAudioDeviceTransportTypeUSB && Wired == kAudioObjectUnknown) Wired = Id;
	}
	return Wired != kAudioObjectUnknown ? Wired : Default;
}
}
#endif

struct FEarImpl : TSharedFromThis<FEarImpl, ESPMode::ThreadSafe>
{
	TFunction<void(TArray<float>&&, double)> OnSentence;
	std::atomic<FEar::EState> State{FEar::EState::Opening};
	std::atomic<float> Level{0};

	/** Guards the sentence being recorded. */
	FCriticalSection Lock;
	TArray<float> Ring, Sentence;
	bool bTaking = false;
	/** When the tail after the release ends, in host seconds. 0 while the button is held. */
	double StopAt = 0, PressedAt = 0, ReleasedAt = 0;
	int32 Take = 0;

	/** Everything from here on belongs to the queue, except bClosed. */
	dispatch_queue_t Queue = dispatch_queue_create("viberide.ear", DISPATCH_QUEUE_SERIAL);
	std::atomic<bool> bClosed{false};
	AVAudioEngine* Engine = nil;
	id Changed = nil;
#if PLATFORM_IOS
	NSMutableArray* Watching = nil;
#else
	AudioObjectPropertyListenerBlock Moved = nil;
#endif
	AudioObjectID Current = kAudioObjectUnknown;
	double CurrentRate = 0;
	int32 Restarts = 0, Failures = 0;

	~FEarImpl() { dispatch_release(Queue); }

	void Finish()
	{
		bTaking = false;
		StopAt = 0;
		Level = 0;
		Ring.Reset(); // or the next sentence would start with the end of this one
		OnSentence(MoveTemp(Sentence), ReleasedAt);
		Sentence.Reset();
	}

	void Hear(const float* Samples, int32 Count, double EndsAt)
	{
		FScopeLock Guard(&Lock);
		if (bTaking)
		{
			const int32 Late = StopAt > 0 ? FMath::Clamp(int32((EndsAt - StopAt) * FEar::Rate), 0, Count) : 0;
			const int32 Room = int32(FEar::LongestSentence * FEar::Rate) - Sentence.Num();
			if (Room > 0) Sentence.Append(Samples, FMath::Min(Room, Count - Late));
			float Sum = 0;
			for (int32 i = 0; i < Count; i++) Sum += Samples[i] * Samples[i];
			const float Loud = FMath::Clamp((10 * FMath::LogX(10.f, Sum / FMath::Max(Count, 1) + 1e-9f) + 55) / 40, 0.f, 1.f);
			Level = FMath::Max(Loud, Level * 0.7f);
			if (StopAt > 0 && EndsAt >= StopAt)
			{
				Finish();
				Samples += Count - Late;
				Count = Late;
			}
		}
		Ring.Append(Samples, Count);
		const int32 Extra = Ring.Num() - FEar::Rate / 2;
		if (Extra > 0) Ring.RemoveAt(0, Extra, EAllowShrinking::No);
	}

	void After(double Seconds, void (^Work)(FEarImpl& Me))
	{
		TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = AsShared();
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(Seconds * NSEC_PER_SEC)), Queue, ^{ if (!Me->bClosed) Work(*Me); });
	}

	void Close()
	{
		if (!Engine) return;
		if (Changed) [[NSNotificationCenter defaultCenter] removeObserver:Changed];
		[Changed release];
		Changed = nil;
		@try
		{
			[Engine.inputNode removeTapOnBus:0];
			[Engine stop];
		}
		@catch (NSException* Problem) { UE_LOG(LogVibeRideVoice, Warning, TEXT("Closing the microphone: %s"), UTF8_TO_TCHAR(Problem.reason.UTF8String)); }
		[Engine release];
		Engine = nil;
		Current = kAudioObjectUnknown;
	}

	void Failed(const FString& Why)
	{
		UE_LOG(LogVibeRideVoice, Warning, TEXT("Microphone: %s"), *Why);
		Close();
		State = FEar::EState::NoMicrophone;
		// A device that has just appeared often refuses the first time. The device listener covers everything later.
		if (++Failures <= 5) After(Failures, ^(FEarImpl& Me) { if (!Me.Engine) Me.Start(); });
	}

	void Start()
	{
		Close();
		const AudioObjectID Id = Device::Choose();
		if (Id == kAudioObjectUnknown)
		{
			if (State != FEar::EState::NoMicrophone) UE_LOG(LogVibeRideVoice, Warning, TEXT("No microphone"));
			State = FEar::EState::NoMicrophone;
			return;
		}
		@autoreleasepool
		{
			@try
			{
				Engine = [[AVAudioEngine alloc] init];
				AVAudioInputNode* Input = Engine.inputNode;
#if !PLATFORM_IOS
				AudioObjectID Wanted = Id;
				const OSStatus Status = AudioUnitSetProperty(Input.audioUnit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &Wanted, sizeof(Wanted));
				if (Status != noErr) return Failed(FString::Printf(TEXT("%s cannot be chosen (%d)"), *Device::Name(Id), int32(Status)));
#endif
				AVAudioFormat* Format = [Input inputFormatForBus:0];
				if (Format.sampleRate <= 0 || Format.channelCount == 0) return Failed(Device::Name(Id) + TEXT(" has no usable format"));
				Listen(Input, Format);

				TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = AsShared();
				Changed = [[[NSNotificationCenter defaultCenter] addObserverForName:AVAudioEngineConfigurationChangeNotification object:Engine queue:nil usingBlock:^(NSNotification*) {
					// The engine may not be touched from inside its own notification.
					Me->After(0.3, ^(FEarImpl& Ear) { Ear.Check(); });
				}] retain];
				[Engine prepare];
				NSError* Error = nil;
				if (![Engine startAndReturnError:&Error]) return Failed(FString::Printf(TEXT("%s did not start: %s"), *Device::Name(Id), UTF8_TO_TCHAR((Error.localizedDescription ?: @"no reason given").UTF8String)));
				Current = Id;
				CurrentRate = Format.sampleRate;
				Failures = 0;
				State = FEar::EState::Open;
				UE_LOG(LogVibeRideVoice, Display, TEXT("Microphone: %s, %.0f Hz, %d channels%s"), *Device::Name(Id), Format.sampleRate, int32(Format.channelCount),
					Device::IsBluetooth(Id) ? TEXT(" (Bluetooth, and there is no other: expect poor music)") : TEXT(""));
			}
			@catch (NSException* Problem) { Failed(UTF8_TO_TCHAR((Problem.reason ?: Problem.name).UTF8String)); }
		}
	}

	void Listen(AVAudioInputNode* Input, AVAudioFormat* Format)
	{
		// The tap can still be in a call after it is removed, so it owns all it uses.
		TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = AsShared();
		AVAudioFormat* Mono = [[[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32 sampleRate:Format.sampleRate channels:1 interleaved:NO] autorelease];
		AVAudioFormat* Wanted = [[[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32 sampleRate:FEar::Rate channels:1 interleaved:NO] autorelease];
		AVAudioConverter* Converter = [[[AVAudioConverter alloc] initFromFormat:Mono toFormat:Wanted] autorelease];
		[Input installTapOnBus:0 bufferSize:AVAudioFrameCount(Format.sampleRate / 50) format:nil block:^(AVAudioPCMBuffer* Buffer, AVAudioTime* When) {
			const AVAudioFrameCount Count = Buffer.frameLength;
			// A rate that changed under us: the notification restarts everything in a moment.
			if (!Count || !Buffer.floatChannelData || Buffer.format.sampleRate != Mono.sampleRate) return;
			@autoreleasepool
			{
				AVAudioPCMBuffer* In = [[[AVAudioPCMBuffer alloc] initWithPCMFormat:Mono frameCapacity:Count] autorelease];
				In.frameLength = Count;
				const int32 Channels = Buffer.format.channelCount, Stride = Buffer.stride;
				float* To = In.floatChannelData[0];
				for (AVAudioFrameCount i = 0; i < Count; i++)
				{
					float Sum = 0;
					for (int32 c = 0; c < Channels; c++) Sum += Buffer.floatChannelData[c][i * Stride];
					To[i] = Sum / Channels;
				}
				AVAudioPCMBuffer* Out = [[[AVAudioPCMBuffer alloc] initWithPCMFormat:Wanted frameCapacity:AVAudioFrameCount(Count * FEar::Rate / Mono.sampleRate) + 64] autorelease];
				__block bool bGiven = false;
				NSError* Error = nil;
				[Converter convertToBuffer:Out error:&Error withInputFromBlock:^AVAudioBuffer*(AVAudioPacketCount, AVAudioConverterInputStatus* Status) {
					*Status = bGiven ? AVAudioConverterInputStatus_NoDataNow : AVAudioConverterInputStatus_HaveData;
					if (bGiven) return nil;
					bGiven = true;
					return In;
				}];
				const double EndsAt = When.hostTimeValid ? [AVAudioTime secondsForHostTime:When.hostTime] + Count / Mono.sampleRate : HostNow();
				if (Out.frameLength) Me->Hear(Out.floatChannelData[0], Out.frameLength, EndsAt);
			}
		}];
	}

	/** Starts again only if something really changed: starting makes notifications of its own. */
	void Check()
	{
		const AudioObjectID Id = Device::Choose();
		if (Engine && Engine.isRunning && Id == Current && [Engine.inputNode inputFormatForBus:0].sampleRate == CurrentRate) return;
		UE_LOG(LogVibeRideVoice, Display, TEXT("The microphone changed, opening it again"));
		Failures = 0;
		Start();
	}

#if PLATFORM_IOS
	void Watch()
	{
		TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = AsShared();
		Watching = [[NSMutableArray alloc] init];
		// Another microphone, the end of a phone call, the return to the app, or the audio service starting again.
		for (NSString* What in @[ AVAudioSessionRouteChangeNotification, AVAudioSessionInterruptionNotification, AVAudioSessionMediaServicesWereResetNotification, @"UIApplicationDidBecomeActiveNotification" ])
		{
			[Watching addObject:[[NSNotificationCenter defaultCenter] addObserverForName:What object:nil queue:nil usingBlock:^(NSNotification*) {
				Me->After(0.3, ^(FEarImpl& Ear) { Ear.Check(); });
			}]];
		}
	}

	void Unwatch()
	{
		for (id Each in Watching) [[NSNotificationCenter defaultCenter] removeObserver:Each];
		[Watching release];
		Watching = nil;
	}
#else
	void Watch()
	{
		TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = AsShared();
		Moved = Block_copy(^(UInt32, const AudioObjectPropertyAddress*) { Me->After(0.3, ^(FEarImpl& Ear) { Ear.Check(); }); });
		for (const AudioObjectPropertySelector What : { kAudioHardwarePropertyDefaultInputDevice, kAudioHardwarePropertyDevices })
		{
			const AudioObjectPropertyAddress Where = Device::At(What);
			AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &Where, Queue, Moved);
		}
	}

	void Unwatch()
	{
		if (!Moved) return;
		for (const AudioObjectPropertySelector What : { kAudioHardwarePropertyDefaultInputDevice, kAudioHardwarePropertyDevices })
		{
			const AudioObjectPropertyAddress Where = Device::At(What);
			AudioObjectRemovePropertyListenerBlock(kAudioObjectSystemObject, &Where, Queue, Moved);
		}
		Block_release(Moved); // it holds us, so this must happen before the last reference can go
		Moved = nil;
	}
#endif
};

FEar::FEar(TFunction<void(TArray<float>&&, double)> OnSentence) : Impl(MakeShared<FEarImpl, ESPMode::ThreadSafe>())
{
	Impl->OnSentence = MoveTemp(OnSentence);
}

FEar::~FEar()
{
	Impl->bClosed = true;
	FEarImpl* Me = &*Impl;
	dispatch_sync(Impl->Queue, ^{ Me->Unwatch(); Me->Close(); });
	FScopeLock Guard(&Impl->Lock);
	Impl->bTaking = false; // a tap still in flight must not call back any more
}

void FEar::Open()
{
	// Without this text macOS ends the app instead of asking.
	if (![[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"])
	{
		UE_LOG(LogVibeRideVoice, Warning, TEXT("This app has no text for the microphone question, so it may not ask"));
		Impl->State = EState::NotAllowed;
		return;
	}
	TSharedRef<FEarImpl, ESPMode::ThreadSafe> Me = Impl;
	void (^Answer)(BOOL) = ^(BOOL bYes) {
		if (!bYes)
		{
			UE_LOG(LogVibeRideVoice, Warning, TEXT("The microphone is not allowed"));
			Me->State = EState::NotAllowed;
			return;
		}
		Me->After(0, ^(FEarImpl& Ear) { Ear.Watch(); Ear.Start(); });
	};
	switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio])
	{
	case AVAuthorizationStatusAuthorized: Answer(YES); break;
	case AVAuthorizationStatusNotDetermined: [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:Answer]; break;
	default: Answer(NO);
	}
}

void FEar::Press()
{
	FScopeLock Guard(&Impl->Lock);
	if (Impl->bTaking && Impl->StopAt <= 0) return;
	if (Impl->bTaking) Impl->Finish();
	Impl->Take++;
	Impl->bTaking = true;
	Impl->PressedAt = HostNow();
	Impl->Sentence = Impl->Ring;
	Impl->Sentence.Reserve(int32(LongestSentence * Rate));
}

bool FEar::Release()
{
	FScopeLock Guard(&Impl->Lock);
	if (!Impl->bTaking || Impl->StopAt > 0) return false;
	const double Now = HostNow();
	if (Now - Impl->PressedAt < ShortestPress)
	{
		Impl->bTaking = false;
		Impl->Level = 0;
		Impl->Sentence.Reset();
		return false;
	}
	Impl->ReleasedAt = FPlatformTime::Seconds();
	Impl->StopAt = Now + 0.2;
	if (Impl->State != EState::Open) Impl->Finish();
	else
	{
		// If the microphone went away, nothing else would end the sentence.
		const int32 Take = Impl->Take;
		Impl->After(0.7, ^(FEarImpl& Ear) {
			FScopeLock Late(&Ear.Lock);
			if (Ear.bTaking && Ear.StopAt > 0 && Ear.Take == Take) Ear.Finish();
		});
	}
	return true;
}

void FEar::Pretend(const TArray<float>& Samples, double EndsIn)
{
	Impl->State = EState::Open;
	Impl->Hear(Samples.GetData(), Samples.Num(), HostNow() + EndsIn);
}

FEar::EState FEar::State() const { return Impl->State; }
float FEar::Level() const { return Impl->Level; }
