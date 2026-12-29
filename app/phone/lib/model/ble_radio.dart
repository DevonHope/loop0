import 'dart:async';
import 'dart:typed_data';

import 'package:loop0/loop0.dart';
import 'package:universal_ble/universal_ble.dart';

import 'radio.dart';

class BleRadio implements BandRadio {
  @override
  Future<RadioState> prepare() async {
    try {
      await UniversalBle.requestPermissions();
    } catch (_) {
      return RadioState.denied;
    }
    // just after the start the phone may not know yet
    for (var i = 0; i < 20; i++) {
      switch (await UniversalBle.getBluetoothAvailabilityState()) {
        case AvailabilityState.poweredOn:
          return RadioState.ready;
        case AvailabilityState.poweredOff:
          return RadioState.off;
        case AvailabilityState.unauthorized:
          return RadioState.denied;
        case AvailabilityState.unsupported:
          return RadioState.missing;
        case AvailabilityState.unknown || AvailabilityState.resetting:
          await Future<void>.delayed(const Duration(milliseconds: 150));
      }
    }
    return RadioState.off;
  }

  @override
  Stream<FoundBand> search() {
    late StreamController<FoundBand> out;
    StreamSubscription<BleDevice>? found;
    out = StreamController(
      onListen: () async {
        found = UniversalBle.scanStream.listen((d) => out.add(FoundBand(d.deviceId, d.rssi ?? -100)));
        try {
          await UniversalBle.startScan(scanFilter: ScanFilter(withServices: [uuidService]));
        } catch (e) {
          out.addError(e);
        }
      },
      onCancel: () async {
        await found?.cancel();
        try {
          await UniversalBle.stopScan();
        } catch (_) {}
      },
    );
    return out.stream;
  }

  @override
  BandLink band(String id) => _BleLink(id);
}

class _BleLink implements BandLink {
  _BleLink(this.id);
  final String id;
  StreamSubscription<Uint8List>? _frames;
  StreamSubscription<bool>? _state;
  void Function()? _gone;
  bool _linked = false, _updates = false;

  /// what one write holds; 20 until the phone and the band have agreed on more
  int _packet = 20;
  late final _BleUpdate _update = _BleUpdate(this);

  @override
  UpdateLink? get update => _updates ? _update : null;

  @override
  Future<void> link() async {
    if (_linked) return;
    await UniversalBle.connect(id, timeout: const Duration(seconds: 30));
    _linked = true;
    // from here on, not only once it is open: the band lets go of a phone that waits too long before it pairs
    await _state?.cancel();
    _state = UniversalBle.connectionStream(id).listen((on) {
      if (on) return;
      _linked = false;
      _gone?.call();
    });
  }

  @override
  Future<void> open(void Function(Uint8List) onFrame, void Function() onClose) async {
    await link(); // again, if the band has let go meanwhile
    _gone = onClose;
    _updates = _BleUpdate.isIn(await UniversalBle.discoverServices(id));
    // our longest frame is 241 bytes; Android starts at 20. An iPhone picks the size itself and the band adapts.
    try {
      _packet = (await UniversalBle.requestMtu(id, 247) - 3).clamp(20, 244);
    } catch (_) {}
    // health data needs a paired phone. Android has a call for it; an iPhone asks by itself when we subscribe.
    if (BleCapabilities.hasSystemPairingApi && await UniversalBle.isPaired(id) != true) {
      await UniversalBle.pair(id, timeout: const Duration(seconds: 60));
    }
    _frames = UniversalBle.characteristicValueStream(id, uuidEvent).listen(onFrame);
    await UniversalBle.subscribeNotifications(id, uuidService, uuidEvent, timeout: const Duration(seconds: 60));
  }

  @override
  Future<void> send(Uint8List frame) => UniversalBle.write(id, uuidService, uuidCommand, frame);

  @override
  Future<void> close() async {
    _gone = null;
    await _frames?.cancel();
    await _state?.cancel();
    await _update.close();
    if (!_linked) return; // gone by itself: another disconnect could hit the next connection
    _linked = false;
    await UniversalBle.disconnect(id);
  }
}

class _BleUpdate implements UpdateLink {
  _BleUpdate(this.link);
  final _BleLink link;
  StreamSubscription<Uint8List>? _data;

  static bool isIn(List<BleService> all) => all.any((s) => BleUuidParser.compareStrings(s.uuid, uuidSmpService));

  @override
  int get packet => link._packet;

  @override
  Future<void> open(void Function(Uint8List bytes) onData) async {
    if (!isIn(await UniversalBle.discoverServices(link.id))) throw const UpdateError('NOT_SUPPORTED');
    await _data?.cancel();
    _data = UniversalBle.characteristicValueStream(link.id, uuidSmp).listen(onData);
    await UniversalBle.subscribeNotifications(link.id, uuidSmpService, uuidSmp, timeout: const Duration(seconds: 30));
  }

  @override
  Future<void> send(Uint8List bytes) => UniversalBle.write(link.id, uuidSmpService, uuidSmp, bytes, withoutResponse: true);

  Future<void> close() async => _data?.cancel();
}
