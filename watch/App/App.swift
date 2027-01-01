import SwiftUI
import WatchKit

final class Delegate: NSObject, WKApplicationDelegate {
    func handleActiveWorkoutRecovery() { Task { await Heart.shared.begin() } }
}

@main
struct VibeRideWatchApp: App {
    @WKApplicationDelegateAdaptor private var delegate: Delegate
    @StateObject private var heart = Heart.shared
    private let red = Color(red: 1, green: 0.16, blue: 0.27)

    var body: some Scene {
        WindowGroup {
            TabView {
                VStack(spacing: 6) {
                    Text(heart.bpm.map(String.init) ?? "--")
                        .font(.system(size: 72, weight: .medium, design: .rounded)).monospacedDigit()
                        .foregroundStyle(red)
                    Text(heart.problem ?? (heart.linked ? "iPad connected" : heart.running ? "Looking for the iPad" : "Stopped"))
                        .font(.footnote).multilineTextAlignment(.center)
                        .foregroundStyle(.secondary)
                }
                // Out of the way, so that nothing ends by accident.
                Button(heart.running ? "End" : "Start") { if heart.running { heart.end() } else { Task { await heart.begin() } } }
                    .tint(red)
            }
            .tabViewStyle(.verticalPage)
            .task { if !ProcessInfo.processInfo.environment.keys.contains("XCTestConfigurationFilePath") { await heart.begin() } }
        }
    }
}
