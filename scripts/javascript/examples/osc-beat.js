// Save one PipeWire output from pw-link -o in beat-sync-port.txt.
// Start an OSC receiver on local UDP port 9000 before running this show.
function sendLiveBeats() {
    const port = read_file("beat-sync-port.txt")?.trim();
    if (!port || !port.includes(":") || /[\r\n]/.test(port)) {
        echo("Save one PipeWire output (node:port) in beat-sync-port.txt.");
        quit();
        return;
    }

    const out = new OscClient("127.0.0.1", "9000");
    const beats = new BeatSource(new AudioJack(port, 2048, 48000));
    beats.onBeat(beat => out.send("/show/beat", "if", beat.beatCount, beat.bpm));
    echo("Sending /show/beat with beat count and BPM to 127.0.0.1:9000.");
}

sendLiveBeats();
