// Run in a fresh SpiderMonkey realm, before any application code.
if (typeof Intl !== "undefined" || typeof WebAssembly !== "undefined") {
    throw new Error("Unexpected Intl or WebAssembly support");
}
if ("Grüße".toUpperCase() !== "GRÜSSE" || 6n * 7n !== 42n) {
    throw new Error("Core JavaScript smoke test failed");
}
Array.from({ length: 7 }, (_, index) => index * 2)
    .reduce((sum, value) => sum + value, 0);
