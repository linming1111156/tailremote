# Web WASM plugin ABI

The viewer can load a user-selected `.wasm` file locally. The bytes are kept in
page memory only and are not uploaded or synchronized. A plugin runs in a
dedicated Web Worker. It has no DOM, network, clipboard, filesystem, or
arbitrary host API access.
The selected module file is limited to 64 MiB by the browser client.

## Module requirements

The module must:

- Import one bounded memory as `env.memory`. The viewer supplies 1 MiB initially
  and caps it at 256 MiB.
- Re-export that memory as `memory`.
- Export `alloc(size: i32) -> i32` and `dealloc(ptr: i32, size: i32) -> void`.
- Export `process_frame(ptr, width, height, timestamp_ms)` for the legacy
  full-resolution path, or `process_frame_scaled(ptr, width, height,
  timestamp_ms)` for the reduced full-screen path. If both are exported, the
  viewer prefers `process_frame_scaled`.
- Optionally export `start()`.

Both frame functions receive tightly packed RGBA8 bytes at `ptr`; the buffer
size is `width * height * 4`. The legacy function receives the full source
frame. The scaled function receives a copy whose longest edge is at most 640
pixels. Each RGBA input is limited to 64 MiB. Frames are offered at most 10
times per second, and a new frame is dropped while the prior call is still
processing. The imported WASM memory is capped at 256 MiB.

## Optional exact-resolution crops

A plugin can export `roi_count()`, `roi_x(i)`, `roi_y(i)`, `roi_width(i)`,
`roi_height(i)`, and `process_roi(ptr, width, height, source_x, source_y,
timestamp_ms)`. After the full-frame call, the viewer reads at most 8 requested
rectangles, crops them directly from the source `ImageBitmap`, and sends their
original-resolution RGBA pixels to `process_roi`. Every crop must fit inside
the source frame; the total crop area per source frame is capped at 16 million
pixels. ROI results use source-frame coordinates.

The viewer also accepts `configure_ui_roi(x, y, width, height) -> i32` as a
convenience for plugins with one statically selected crop. It returns 1 when
accepted and 0 for invalid or overflowing dimensions. The browser still checks
the crop against each actual source frame before copying it.

## Optional result boxes

A plugin can export `result_count()` and the indexed getters `result_x(i)`,
`result_y(i)`, `result_width(i)`, `result_height(i)`, `result_kind(i)`,
`result_class(i)`, `result_score_milli(i)`, and `result_aux(i)`. At most 64
boxes are read after a frame. A plugin may export `result_coordinate_space(i)`:
0 means coordinates from the full-frame call; 1 means source-frame coordinates.
When that getter is absent, kind 1 keeps its original source-coordinate
behavior and other kinds use full-frame coordinates. The viewer maps reduced
full-frame coordinates back to source pixels. Kind 2 may additionally export
`result_mask_ptr(i)`,
`result_mask_width(i)`, and `result_mask_height(i)`. The pointed-to bytes are a
contiguous 8-bit mask, valid until the next frame call; zero is transparent and
255 is fully covered. The viewer copies at most 16 masks of up to 512 × 512
pixels (2 MiB total) and draws each mask over its result box. The result box
sets the source-frame rectangle occupied by that mask. Other kinds remain
box-only, so older plugins continue to work unchanged.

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
