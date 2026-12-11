/*
 * The WebAssembly module on the calling thread: where Bellows.boot() finds it and how it compiles
 * it before the worklet is built.
 *
 * The module is bellows-embedded's C++ compiled in double precision by packages/bellows-wasm, the
 * same engines, effects and kernel the TypeScript runs, playing the TypeScript's samples bit for
 * bit but where the two libms differ in a transcendental's last bit (docs/CONSOLIDATION.md). The
 * package ships it as dist/bellows.wasm beside the bundles. boot() compiles it here, where
 * compileStreaming can overlap the download with compiling and the browser can cache the code, and
 * hands the compiled module to the processor through processorOptions; the processor builds the
 * module's kernel from it (kernel/worklet-entry.ts) and plays the module's units, and anything the
 * module does not carry (a plugin's engine, a custom def) plays in JavaScript in the same render.
 *
 * Nothing here is on the audio path, and nothing here is needed where the module is not used:
 * Bellows.boot({ dsp: 'js' }) never fetches it.
 */

/** Where the module can come from: a URL, a compiled module, its bytes, or a fetch's response. */
export type WasmSource = string | URL | WebAssembly.Module | ArrayBuffer | ArrayBufferView | Response;

/**
 * bellows.wasm beside this bundle. Written as the static `new URL('./x', import.meta.url)` form so a
 * bundler that builds a page from the published package (Vite, webpack 5, Parcel) copies the file
 * and rewrites the URL; the library's own build is told to leave it alone. In the standalone
 * script, import.meta.url is the script's own URL.
 */
export function defaultWasmUrl(): URL | undefined {
  try {
    return new URL(/* @vite-ignore */ './bellows.wasm', import.meta.url);
  } catch {
    return undefined;
  }
}

/** Whether this realm can compile WebAssembly at all. */
export function hasWebAssembly(): boolean {
  return typeof WebAssembly === 'object' && WebAssembly !== null && typeof WebAssembly.compile === 'function';
}

/**
 * Compile the module from a source, or from bellows.wasm beside the bundle when none is given.
 * Rejects where WebAssembly is missing or refused (a Content-Security-Policy without
 * 'wasm-unsafe-eval'), when the fetch fails, or when the bytes are not a module.
 */
export async function compileWasm(src?: WasmSource): Promise<WebAssembly.Module> {
  if (!hasWebAssembly()) throw new Error('this environment has no WebAssembly');
  if (src instanceof WebAssembly.Module) return src;
  if (src instanceof ArrayBuffer) return WebAssembly.compile(src);
  if (ArrayBuffer.isView(src)) return WebAssembly.compile(new Uint8Array(src.buffer, src.byteOffset, src.byteLength).slice());
  let res: Response;
  if (typeof src === 'object' && typeof Response === 'function' && src instanceof Response) res = src;
  else {
    const url = (src as string | URL | undefined) ?? defaultWasmUrl();
    if (!url) throw new Error('no URL for bellows.wasm (pass Bellows.boot({ wasm }))');
    if (typeof fetch !== 'function') throw new Error('no fetch to load ' + String(url) + ' with');
    res = await fetch(url);
  }
  if (!res.ok) throw new Error(`${res.url || 'bellows.wasm'} answered ${res.status}`);
  /* compileStreaming insists on the application/wasm type; a server that sends another takes the slower path */
  const type = res.headers.get('content-type') ?? '';
  if (typeof WebAssembly.compileStreaming === 'function' && type.split(';')[0].trim() === 'application/wasm') {
    return WebAssembly.compileStreaming(res);
  }
  return WebAssembly.compile(await res.arrayBuffer());
}
