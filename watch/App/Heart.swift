import HealthKit
import WatchKit

/// Stage 1: a workout session that measures the heart rate and keeps the app running, and a link that carries it to the iPad.
/// The session is thrown away at the end, because the iPad saves the ride.
@MainActor
final class Heart: NSObject, ObservableObject {
    static let shared = Heart()

    @Published private(set) var bpm: Int?
    @Published private(set) var linked = false
    @Published private(set) var running = false
    @Published private(set) var problem: String?

    private let store = HKHealthStore()
    private let radio = Radio()
    private var session: HKWorkoutSession?
    private var builder: HKLiveWorkoutBuilder?
    private var timer: Timer?
    private var start = Date.now, lastTick = Date.now, lastLink = Date.now
    private var firstLink: Date?
    private var measured: (bpm: Int, at: Date)?
    private var number = 0
    private var asleep = false
    private var starting = false
    /// Lines for the iPad, so that one log holds both sides. They wait here while there is no link.
    private var lines: [String] = []
    private var file: FileHandle?

    override private init() {
        super.init()
        radio.note = { [weak self] in self?.note($0) }
        radio.changed = { [weak self] on in
            guard let self else { return }
            linked = on
            lastLink = .now
            if on, firstLink == nil { firstLink = .now }
        }
    }

    func begin() async {
        guard !running, !starting else { return }
        starting = true
        defer { starting = false }
        problem = nil
        do {
            if let old = try? await store.recoverActiveWorkoutSession() { attach(old); run(from: old.startDate ?? .now); note("recovered after the app was closed"); return }
            try await store.requestAuthorization(toShare: [.workoutType()], read: [HKQuantityType(.heartRate)])
            let setup = HKWorkoutConfiguration()
            setup.activityType = .cycling
            setup.locationType = .indoor
            let new = try HKWorkoutSession(healthStore: store, configuration: setup)
            attach(new)
            let now = Date.now
            new.startActivity(with: now)
            try await builder?.beginCollection(at: now)
            run(from: now)
        } catch {
            session?.end()
            session = nil; builder = nil
            problem = error.localizedDescription
        }
    }

    private func attach(_ session: HKWorkoutSession) {
        let builder = session.associatedWorkoutBuilder()
        builder.dataSource = HKLiveWorkoutDataSource(healthStore: store, workoutConfiguration: session.workoutConfiguration)
        session.delegate = self
        builder.delegate = self
        self.session = session
        self.builder = builder
    }

    private func run(from date: Date) {
        start = date; lastTick = .now; lastLink = .now
        firstLink = nil; measured = nil; number = 0; lines = []
        open()
        running = true
        let info = Bundle.main.infoDictionary
        note("started on watchOS \(WKInterfaceDevice.current().systemVersion), background \(info?["UIBackgroundModes"] as? [String] ?? [])")
        radio.start()
        let new = Timer(timeInterval: 1, repeats: true) { _ in MainActor.assumeIsolated { Heart.shared.tick() } }
        RunLoop.main.add(new, forMode: .common)
        timer = new
    }

    func end(_ why: String = "ended by hand") {
        guard running else { return }
        running = false
        note(why)
        flush()
        timer?.invalidate(); timer = nil
        let session = session, builder = builder
        self.session = nil; self.builder = nil
        session?.end()
        builder?.discardWorkout()
        bpm = nil
        try? file?.close(); file = nil
        // Time for the last lines to leave.
        Task { try? await Task.sleep(for: .seconds(1)); if !running { radio.stop() } }
    }

    private func tick() {
        let now = Date.now
        let late = now.timeIntervalSince(lastTick)
        if late > 3 { note(String(format: "the app did not run for %.1f s", late)) }
        lastTick = now
        let down = WKApplication.shared().applicationState != .active
        if down != asleep {
            asleep = down
            note(down ? "wrist down" : "wrist up, \(radio.heard) callbacks meanwhile")
            radio.heard = 0
        }
        let fresh = measured.flatMap { now.timeIntervalSince($0.at) < 15 ? $0.bpm : nil }
        if fresh != bpm { bpm = fresh }
        radio.tick()
        let elapsed = now.timeIntervalSince(start)
        if Int(elapsed) / 2 > number {
            number = Int(elapsed) / 2
            var message = Message(bpm: measured?.bpm, start: start)
            message.age = measured.map { now.timeIntervalSince($0.at) } ?? 0
            message.asleep = asleep; message.number = number; message.elapsed = elapsed; message.drops = radio.drops
            _ = radio.send(message.bytes)
        }
        flush()
        // The hour without listening is the real test. Afterwards, find out whether listening ends the link.
        if let firstLink, now.timeIntervalSince(firstLink) > 3600 { radio.listen() }
        if !linked, now.timeIntervalSince(lastLink) > 1800 { end("no iPad for 30 minutes") }
    }

    // Log

    private func open() {
        let url = URL.documentsDirectory.appending(path: "watch-\(Int(start.timeIntervalSince1970)).log")
        if !FileManager.default.fileExists(atPath: url.path) { FileManager.default.createFile(atPath: url.path, contents: nil) }
        file = try? FileHandle(forWritingTo: url)
        _ = try? file?.seekToEnd()
    }
    private func note(_ text: String) {
        let line = "\(Int(Date.now.timeIntervalSince(start))) s: \(text)"
        NSLog("%@", line)
        try? file?.write(contentsOf: Data((line + "\n").utf8))
        lines.append(line)
        if lines.count > 200 { lines.removeFirst() }
    }
    private func flush() { while let line = lines.first, radio.send(line: line) { lines.removeFirst() } }
}

extension Heart: HKWorkoutSessionDelegate {
    nonisolated func workoutSession(_ s: HKWorkoutSession, didChangeTo to: HKWorkoutSessionState, from: HKWorkoutSessionState, date: Date) {
        Task { @MainActor in if s === self.session, to == .ended || to == .stopped { self.end("the session ended, perhaps for another workout app") } }
    }
    nonisolated func workoutSession(_ s: HKWorkoutSession, didFailWithError error: Error) {
        Task { @MainActor in
            guard s === self.session, self.running else { return }
            self.end("the session failed: \(error.localizedDescription)")
            self.problem = error.localizedDescription
        }
    }
}

extension Heart: HKLiveWorkoutBuilderDelegate {
    nonisolated func workoutBuilderDidCollectEvent(_ b: HKLiveWorkoutBuilder) {}
    nonisolated func workoutBuilder(_ b: HKLiveWorkoutBuilder, didCollectDataOf types: Set<HKSampleType>) {
        let kind = HKQuantityType(.heartRate)
        guard types.contains(kind), let all = b.statistics(for: kind), let last = all.mostRecentQuantity() else { return }
        let value = Int(last.doubleValue(for: .count().unitDivided(by: .minute())).rounded())
        let at = all.mostRecentQuantityDateInterval()?.end ?? .now
        Task { @MainActor in if b === self.builder { self.measured = (value, at) } }
    }
}
