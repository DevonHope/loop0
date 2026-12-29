"""The Bluetooth transport with a made-up bleak: which band it takes, and that nothing stays connected after a failure. Nothing goes over the air."""
import asyncio, sys, types
from loop0 import Band, BleTransport, SimTransport
from loop0 import protocol as p

class Client:
    made, refuse, stuck = [], False, False
    def __init__(self, dev, disconnected_callback=None): self.dev, self.up = dev, False; Client.made.append(self)
    async def connect(self): self.up = True
    async def start_notify(self, *_):
        if Client.refuse: raise PermissionError("pairing refused")
    async def disconnect(self):
        self.up = False
        if Client.stuck: raise OSError("the adapter is gone")

class Scanner:
    near = []
    @staticmethod
    async def discover(timeout, return_adv):
        return {a: (types.SimpleNamespace(address=a), types.SimpleNamespace(rssi=r, service_uuids=u)) for a, r, u in Scanner.near}
    @staticmethod
    async def find_device_by_filter(f, timeout):
        return next((types.SimpleNamespace(address=a) for a, r, u in Scanner.near if f(None, types.SimpleNamespace(service_uuids=u))), None)

sys.modules["bleak"] = types.SimpleNamespace(BleakClient=Client, BleakScanner=Scanner)
OURS = [p.UUID_SERVICE]

async def raises(kind, do):
    try: await do
    except kind as e: return str(e)
    raise SystemExit(f"no {kind.__name__}")

async def main():
    async def opened(**k):
        t = BleTransport(**k); await t.open(lambda f: None); return t
    await raises(RuntimeError, opened())
    Scanner.near = [("watch", -20, ["180d"]), ("far", -80, OURS), ("mine", -50, OURS)]
    t = await opened(); assert t.c.dev.address == "mine", "the nearest band, not the first one heard"
    c = t.c; await t.close(); assert not c.up; await t.close()
    Scanner.near = [("a", -62, OURS), ("b", -50, OURS)]
    said = await raises(RuntimeError, opened()); assert "b (-50 dBm), a (-62 dBm)" in said, said
    t = await opened(address="a"); assert t.c.dev == "a", "an address decides"; await t.close()
    Client.refuse = True
    for Client.stuck in (False, True):
        async def use():
            async with Band(BleTransport(address="a")): pass
        await raises(PermissionError, use()); assert not Client.made[-1].up, "a refused pairing leaves the band connected"
    # any other transport that fails half way is closed too
    class Half:
        closed = 0
        async def open(self, *_): raise PermissionError("no")
        async def close(self): self.closed += 1; raise OSError("again")
    h = Half()
    async def use():
        async with Band(h): pass
    await raises(PermissionError, use()); assert h.closed == 1
    async def no_program():
        async with Band(SimTransport("/no/such/program")): pass
    await raises(FileNotFoundError, no_program())
    print("the transport takes the nearest band, does not guess between two, and lets go after a failure")

asyncio.run(main())
