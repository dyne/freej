#!/usr/bin/env python3
"""Exercise OSC JS bindings using real UDP packets and the native CLI."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from replay import osc_packet, osc_string


def bundle(seconds, fraction, *packets):
    return osc_string("#bundle") + struct.pack(">II", seconds, fraction) + b"".join(
        struct.pack(">I", len(packet)) + packet for packet in packets
    )


def take_port():
    with socket.socket(type=socket.SOCK_DGRAM) as reserved:
        reserved.bind(("127.0.0.1", 0))
        return reserved.getsockname()[1]


def run(freej, work, source, marker):
    show = work / "osc.js"
    show.write_text(source)
    result = subprocess.run(
        [freej, "-c", "-D", "1", "-s", "80x60", "-j", str(show)],
        cwd=work, env=dict(os.environ, HOME=str(work), SDL_VIDEODRIVER="dummy"),
        capture_output=True, text=True, timeout=8,
    )
    assert result.returncode == 1 and marker in result.stdout, result.stdout + result.stderr


def client(freej, work):
    with socket.socket(type=socket.SOCK_DGRAM) as first, socket.socket(type=socket.SOCK_DGRAM) as second:
        for peer in (first, second):
            peer.bind(("127.0.0.1", 0))
            peer.settimeout(1)
        first_port, second_port = (s.getsockname()[1] for s in (first, second))
        source_port = take_port()
        run(freej, work, f'''
const a = new OscClient("127.0.0.1", "{first_port}");
const b = new OscClient("127.0.0.1", "{second_port}", "{source_port}");
function rejects(fn) {{
    try {{ fn(); }} catch (err) {{ return; }}
    throw Error("expected an OSC error");
}}
rejects(() => a.sendBundle(null, [["/partial", ""], ["/invalid", "i"]]));
rejects(() => a.sendBundle(-1, [["/invalid", ""]]));
a.send("/first", "ifs", 7, 0.5, "intro");
b.sendBundle(1700000000250, [["/cue", "i", -2], ["/go", ""]]);
const trigger = new TriggerController();
trigger.frame = function () {{
    a.sendBundle(null, [["/trigger", "s", "frame"]]);
    b.close();
    b.close();
    rejects(() => b.send("/closed", ""));
    const c = new OscClient("127.0.0.1", "{second_port}", "{source_port}");
    c.send("/reopened", "");
    c.close();
    echo("OSC client passed");
    quit();
}};
register_controller(trigger);
''', "OSC client passed")
        data, address = first.recvfrom(1024)
        assert data == osc_packet("/first", "ifs", struct.pack(">if", 7, 0.5) + osc_string("intro"))
        assert address[1] != source_port
        assert first.recvfrom(1024) == (
            bundle(0, 1, osc_packet("/trigger", "s", osc_string("frame"))), address
        )
        assert second.recvfrom(1024) == (
            bundle(3908988800, 0x40000000, osc_packet("/cue", "i", struct.pack(">i", -2)),
                   osc_packet("/go")), ("127.0.0.1", source_port)
        )
        assert second.recvfrom(1024) == (osc_packet("/reopened"), ("127.0.0.1", source_port))
        for peer in (first, second):
            peer.setblocking(False)
            try:
                extra = peer.recvfrom(1024)
            except BlockingIOError:
                continue
            raise AssertionError(f"unexpected OSC packet {extra!r}")


def queue(freej, work):
    port = take_port()
    run(freej, work, f'''
const osc = new OscController("{port}");
const out = new OscClient("127.0.0.1", "{port}");
if (osc.queueStats().capacity !== 1024) throw Error("default capacity");
osc.setQueueCapacity(3);
const seen = [];
osc.cue = value => seen.push("cue" + value);
osc.position = value => seen.push("position" + value);
osc.timed = () => seen.push(Date.now() >= deadline - 5 ? "timed" : "early");
osc.add_method("/cue", "i", "cue");
osc.add_method("/position", "i", "position", "latest");
osc.add_method("/timed", "", "timed");
osc.start();
out.sendBundle(null, [
    ["/position", "i", 1], ["/cue", "i", 10], ["/position", "i", 2],
    ["/cue", "i", 11], ["/cue", "i", 12]
]);
const trigger = new TriggerController();
let registered = false;
let deadline;
trigger.frame = function () {{
    const stats = osc.queueStats();
    if (!registered && stats.dropped === 1) {{
        if (stats.pending !== 3 || stats.coalesced !== 1) throw Error(JSON.stringify(stats));
        osc.setQueueCapacity(2);
        if (osc.queueStats().dropped !== 2) throw Error("resize did not count the drop");
        register_controller(osc);
        registered = true;
        return;
    }}
    if (seen.length === 2 && deadline === undefined) {{
        deadline = Date.now() + 250;
        out.sendBundle(deadline, [["/timed", ""]]);
    }}
    if (seen.length >= 3) {{
        if (seen.join(",") !== "cue10,position2,timed" || stats.pending !== 0 ||
            stats.capacity !== 2 || stats.coalesced !== 1 || stats.dropped !== 2)
            throw Error(JSON.stringify({{seen, stats}}));
        echo("OSC queue passed");
        quit();
    }}
}};
register_controller(trigger);
''', "OSC queue passed")


if __name__ == "__main__":
    freej = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="freej-osc-") as directory:
        work = Path(directory)
        client(freej, work)
        print("PASS OSC client, two destinations, event send and bundle wire format", flush=True)
        queue(freej, work)
        print("PASS OSC queue limit, drop counts, coalescing, FIFO and scheduled receive")
