import Foundation

/// Finds the iPad and finds it again after a drop. Only decides; Radio does what it says.
/// It asks for the iPad it knows and scans at the same time: an iPad changes its Bluetooth address every few minutes,
/// and a pending connection to the old one may never complete.
struct Link {
    enum Event { case radioOn, radioOff, found(UUID), connected(UUID), opened, noService, lost(UUID), tick }
    enum Action: Equatable { case connect(UUID), cancel(UUID), scan, stopScan, discover(UUID) }
    enum State: Equatable { case off, searching, opening, ready }

    private(set) var state = State.off
    private(set) var ipad: UUID?
    /// When the current attempt began.
    private var since = Date.distantPast

    mutating func handle(_ event: Event, at now: Date = .now) -> [Action] {
        switch event {
        case .radioOn: return search(now)
        case .radioOff: state = .off; return []
        case .found(let id):
            guard state == .searching else { return [] }
            let old = ipad
            ipad = id
            since = now
            if let old, old != id { return [.cancel(old), .stopScan, .connect(id)] }
            return [.stopScan, .connect(id)]
        case .connected(let id):
            guard state == .searching, id == ipad else { return [.cancel(id)] }
            state = .opening
            since = now
            return [.stopScan, .discover(id)]
        case .opened:
            if state == .opening { state = .ready }
            return []
        case .noService:
            // That iPad is there, but Vibe Ride is not running on it. Only a scan can tell when it is.
            guard state == .opening || state == .ready, let old = ipad else { return [] }
            ipad = nil
            return [.cancel(old)] + search(now)
        case .lost(let id):
            guard id == ipad, state != .off else { return [] }
            return search(now)
        case .tick:
            guard state == .searching || state == .opening, now.timeIntervalSince(since) > 20 else { return [] }
            let old = ipad.map { [Action.cancel($0)] } ?? []
            if state == .opening { ipad = nil }
            return old + [.stopScan] + search(now)
        }
    }

    private mutating func search(_ now: Date) -> [Action] {
        state = .searching
        since = now
        return [.scan] + (ipad.map { [.connect($0)] } ?? [])
    }
}
