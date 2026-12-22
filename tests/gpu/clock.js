// Executed by the actual show callback dispatcher, once per captured tick.
let calls = 0;
on_show_frame(() => {
    const time = show_time();
    if (time.frame !== calls || time.num !== calls || time.den !== 25 ||
        time.seconds !== calls / 25 || time.finished)
        throw new Error("replay script clock or invocation count changed");
    ++calls;
    echo("GPU_CLOCK " + JSON.stringify({frame: time.frame, calls,
                                       num: time.num, den: time.den}));
});
