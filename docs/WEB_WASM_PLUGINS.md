# Web WASM plugin ABI

The viewer can load a user-selected `.wasm` file locally. The bytes are kept in
page memory only and are not uploaded or synchronized. A plugin runs in a
dedicated Web Worker and receives full-resolution RGBA frames. It has no DOM, network,
clipboard, filesystem, or arbitrary host API access.

## Module requirements

The module must:

- Import one bounded memory as `env.memory`. The viewer supplies 1 MiB initially
  and caps it at 256 MiB.
- Re-export that memory as `memory`.
- Export `alloc(size: i32) -> i32`, `dealloc(ptr: i32, size: i32) -> void`, and
  `process_frame(ptr: i32, width: i32, height: i32, timestamp_ms: i32) -> void`.
- Optionally export `start()`.

`process_frame` receives tightly packed full-resolution RGBA8 bytes at `ptr`;
the buffer size is `width * height * 4`. Frames larger than 64 MiB in RGBA form
are rejected. Frames are offered at most 10 times per second, and a new frame
is dropped while the prior call is still processing. The imported WASM memory
is capped at 256 MiB.

## Allowed imports

Only these function imports are accepted:

- `host.request_key(ptr: i32, len: i32, down: i32)`: UTF-8 `KeyboardEvent.code`
  plus `down` (nonzero) or `up` (zero). Keys are allowlisted, at most 8 can be
  held simultaneously, and no more than 30 key-down requests per second are
  accepted. Key-up requests for held keys always pass so they cannot be blocked
  by the rate limit.
- `host.log(ptr: i32, len: i32)`: short status text shown in the plugin panel.

Held keys are released when the plugin stops, the connection is lost, or the
viewer page goes into the background. A frame call that takes more than two
seconds stops the plugin.

## Trust and compatibility

Load only modules you trust. A Worker isolates the module from page APIs, but a
module can still consume CPU while it runs. The current viewer version does not
persist plugin files across reloads. This ABI is an initial interface and may
gain a version field before third-party plugin compatibility is promised.

The plugin loader does not include PureCV. If a separately built module uses
PureCV, its distributor remains responsible for the applicable LGPL terms.
