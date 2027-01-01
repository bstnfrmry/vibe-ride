import CoreBluetooth

enum Uuid {
    static let service = CBUUID(string: "7B1D0001-52A4-4C6E-9D0B-5A1E8C3F7A10")
    static let heart = CBUUID(string: "7B1D0002-52A4-4C6E-9D0B-5A1E8C3F7A10")
    static let log = CBUUID(string: "7B1D0003-52A4-4C6E-9D0B-5A1E8C3F7A10")
    static let ride = CBUUID(string: "7B1D0004-52A4-4C6E-9D0B-5A1E8C3F7A10")
}

/// Bluetooth, as the central: a Watch cannot be anything else. It writes without asking for an answer, and listens to nothing by default,
/// because watchOS is reported to hang up on an app in the background after 200 incoming notifications.
final class Radio: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    private var central: CBCentralManager?
    private var link = Link()
    private var known: [UUID: CBPeripheral] = [:]
    private var heart: CBCharacteristic?, log: CBCharacteristic?, ride: CBCharacteristic?
    private(set) var drops = 0
    /// What Bluetooth told us since the wrist went down, to test that limit.
    var heard = 0
    private var wasReady = false
    private var lostAt: Date?
    var note: (String) -> Void = { _ in }
    var changed: (Bool) -> Void = { _ in }
    var isReady: Bool { link.state == .ready }

    func start() {
        if central == nil { central = CBCentralManager(delegate: self, queue: .main) }
    }
    func stop() {
        if let id = link.ipad, let ipad = known[id] { central?.cancelPeripheralConnection(ipad) }
        if central?.state == .poweredOn { central?.stopScan() }
        central?.delegate = nil
        central = nil
        link = Link()
        forget()
        known = [:]; drops = 0; wasReady = false; lostAt = nil
        changed(false)
    }
    func tick() { run(.tick) }

    func send(_ data: Data) -> Bool { write(data, to: heart) }
    func send(line: String) -> Bool {
        guard let ipad = link.ipad.flatMap({ known[$0] }), let data = line.data(using: .utf8) else { return false }
        return write(data.prefix(ipad.maximumWriteValueLength(for: .withoutResponse)), to: log)
    }
    func listen() {
        guard isReady, let ride, !ride.isNotifying, let ipad = ride.service?.peripheral else { return }
        note("listening to the iPad from here on")
        ipad.setNotifyValue(true, for: ride)
    }

    private func write(_ data: Data, to item: CBCharacteristic?) -> Bool {
        guard isReady, let item, let ipad = item.service?.peripheral, ipad.state == .connected, ipad.canSendWriteWithoutResponse else { return false }
        ipad.writeValue(data, for: item, type: .withoutResponse)
        return true
    }
    private func forget() { heart = nil; log = nil; ride = nil }

    private func run(_ event: Link.Event) {
        let actions = link.handle(event)
        if link.state != .ready { forget() }
        if isReady != wasReady {
            wasReady = isReady
            if isReady {
                note("linked" + (lostAt.map { String(format: " again after %.1f s", Date.now.timeIntervalSince($0)) } ?? ""))
            } else {
                drops += 1
                lostAt = .now
                note("drop \(drops), \(heard) callbacks since the wrist went down")
            }
            changed(isReady)
        }
        guard let central, central.state == .poweredOn else { return }
        for action in actions {
            switch action {
            case .scan: central.scanForPeripherals(withServices: [Uuid.service])
            case .stopScan: central.stopScan()
            case .connect(let id): if let ipad = known[id] { central.connect(ipad) }
            case .cancel(let id): if let ipad = known[id] { central.cancelPeripheralConnection(ipad) }
            case .discover(let id): known[id]?.discoverServices([Uuid.service])
            }
        }
    }

    // Central

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        heard += 1
        note("Bluetooth state \(c.state.rawValue)")
        run(c.state == .poweredOn ? .radioOn : .radioOff)
    }
    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String: Any], rssi: NSNumber) {
        heard += 1
        if link.state == .searching { note("found by scan, \(rssi) dBm\(p.identifier == link.ipad ? "" : ", new address")") }
        known[p.identifier] = p
        p.delegate = self
        run(.found(p.identifier))
    }
    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) { heard += 1; run(.connected(p.identifier)) }
    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        heard += 1
        note("could not connect: \(error?.localizedDescription ?? "no reason")")
        // Link tries again at its next timeout, not at once in a circle.
    }
    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        heard += 1
        if p.identifier == link.ipad { note("hung up: \(error.map { "\(($0 as NSError).code) \($0.localizedDescription)" } ?? "no error given")") }
        run(.lost(p.identifier))
    }

    // Peripheral

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        heard += 1
        guard p.identifier == link.ipad else { return }
        guard let service = p.services?.first(where: { $0.uuid == Uuid.service }) else { run(.noService); return }
        p.discoverCharacteristics(nil, for: service)
    }
    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        heard += 1
        guard p.identifier == link.ipad else { return }
        let all = service.characteristics ?? []
        guard let found = all.first(where: { $0.uuid == Uuid.heart }) else { run(.noService); return }
        heart = found
        log = all.first { $0.uuid == Uuid.log }
        ride = all.first { $0.uuid == Uuid.ride }
        run(.opened)
    }
    func peripheral(_ p: CBPeripheral, didModifyServices gone: [CBService]) {
        heard += 1
        if p.identifier == link.ipad, gone.contains(where: { $0.uuid == Uuid.service }) { note("Vibe Ride closed on the iPad"); run(.noService) }
    }
    func peripheral(_ p: CBPeripheral, didUpdateValueFor item: CBCharacteristic, error: Error?) { heard += 1 }
    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) { heard += 1 }
}
