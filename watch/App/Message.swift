import Foundation

/// What the Watch writes every two seconds. The iPad reads the same bytes in Devices/Watch.cpp.
struct Message {
    static let size = 13
    var bpm: Int?
    /// Seconds since the heart rate was measured.
    var age: Double = 0
    /// The wrist is down, or another app is in front.
    var asleep = false
    var start: Date
    /// Counts on while there is no link, so a jump means messages that were never sent.
    var number = 0
    var elapsed: Double = 0
    var drops = 0

    var bytes: Data {
        var out = Data([1, UInt8(clamping: bpm ?? 0), bpm == nil ? 255 : UInt8(clamping: Int(age)), asleep ? 1 : 0])
        func put<T: FixedWidthInteger>(_ value: T) { withUnsafeBytes(of: value.littleEndian) { out.append(contentsOf: $0) } }
        put(UInt32(clamping: Int(start.timeIntervalSince1970)))
        put(UInt16(truncatingIfNeeded: number))
        put(UInt16(clamping: Int(elapsed)))
        out.append(UInt8(clamping: drops))
        return out
    }
}
