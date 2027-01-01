import XCTest
@testable import VibeRideWatch

final class WatchTests: XCTestCase {
    private let a = UUID(), b = UUID(), t = Date(timeIntervalSince1970: 1000)

    /// The same bytes are read back in DevicesTests.cpp.
    func testMessage() {
        let m = Message(bpm: 142, age: 3.9, asleep: true, start: Date(timeIntervalSince1970: 0x01020304), number: 300, elapsed: 601, drops: 2)
        XCTAssertEqual(Array(m.bytes), [1, 142, 3, 1, 4, 3, 2, 1, 0x2C, 1, 0x59, 2, 2])
        XCTAssertEqual(m.bytes.count, Message.size)
        XCTAssertEqual(Array(Message(start: t).bytes.prefix(3)), [1, 0, 255])
    }

    private func ready() -> Link {
        var l = Link()
        XCTAssertEqual(l.handle(.radioOn, at: t), [.scan])
        XCTAssertEqual(l.handle(.found(a), at: t), [.stopScan, .connect(a)])
        XCTAssertEqual(l.handle(.connected(a), at: t), [.stopScan, .discover(a)])
        XCTAssertEqual(l.handle(.opened, at: t), [])
        XCTAssertEqual(l.state, .ready)
        return l
    }
    func testDropAsksForTheKnownIPadAndScans() {
        var l = ready()
        XCTAssertEqual(l.handle(.lost(a), at: t), [.scan, .connect(a)])
        XCTAssertEqual(l.handle(.connected(a), at: t), [.stopScan, .discover(a)])
    }
    func testNewAddress() {
        var l = ready()
        _ = l.handle(.lost(a), at: t)
        XCTAssertEqual(l.handle(.found(b), at: t), [.cancel(a), .stopScan, .connect(b)])
        XCTAssertEqual(l.handle(.lost(a), at: t), [], "the cancelled one is not a drop")
        XCTAssertEqual(l.handle(.connected(b), at: t), [.stopScan, .discover(b)])
    }
    func testNeverGivesUp() {
        var l = ready()
        _ = l.handle(.lost(a), at: t)
        XCTAssertEqual(l.handle(.tick, at: t + 10), [])
        for i in 1...100 { XCTAssertEqual(l.handle(.tick, at: t + Double(i) * 21), [.cancel(a), .stopScan, .scan, .connect(a)]) }
    }
    func testVibeRideClosedOnTheIPad() {
        var l = ready()
        XCTAssertEqual(l.handle(.noService, at: t), [.cancel(a), .scan])
        XCTAssertEqual(l.handle(.lost(a), at: t), [])
        XCTAssertEqual(l.handle(.found(a), at: t), [.stopScan, .connect(a)])
    }
    func testStuckOpening() {
        var l = Link()
        _ = l.handle(.radioOn, at: t); _ = l.handle(.found(a), at: t); _ = l.handle(.connected(a), at: t)
        XCTAssertEqual(l.handle(.tick, at: t + 21), [.cancel(a), .stopScan, .scan])
    }
    func testRadioOffAndOn() {
        var l = ready()
        _ = l.handle(.radioOff, at: t)
        XCTAssertEqual(l.handle(.lost(a), at: t), [])
        XCTAssertEqual(l.handle(.radioOn, at: t), [.scan, .connect(a)])
    }
}
