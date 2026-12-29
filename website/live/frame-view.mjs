// Private to the runtime and its worker. Consumers use the view synchronously
// before any other WASM call and keep neither the view nor its backing buffer.
export const frameView = new WeakMap()
