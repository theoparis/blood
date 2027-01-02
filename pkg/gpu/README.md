# gpu

Pure-Blood, zero-FFI core primitives designed for GPU hosts (such as `pkg/ui` and native or
WebGPU backends; used in-repo by `pkg/ui/render_plan` and `pkg/ui`). `caps: []`, zero
dependencies beyond `std`, zero raw-language escape hatches, and every
post-construction hot path in the core modules (`layout`, `lease`, `ring`, `cache`, including
`CacheKey.hash_bytes` and `CacheKey.hash_pair`) carries `@budget(max_heap_allocs: 0)`. The
in-memory `Gpu.Sim` test layer allocates backing byte vectors and command records for simulation
and does not rasterize render-pass attachment ops (`ClearColor` / `LoadOp` / `StoreOp`) or
scan index-buffer contents / `base_vertex` values during `draw_indexed` (it validates index-buffer
offset/range, all required vertex-buffer slots, and per-instance bounds). Each `provide { Gpu.Sim }` automatically mints a unique `SIM_ISSUER_TAG`-tagged issuer ID via
`std.sync.next_unique_id()`; passing a `move`-consumed handle into another scope traps instead
of silently leaking it.

Backend drivers (Metal, D3D12, Vulkan/wgpu, browser WebGPU) stay outside this package and own the
hardware last mile. They report limits through `DeviceCapabilities` and adapt native surface
creation, safe swapchain presentation, and external-memory sharing through `extensions.blood`.

## Modules

| File | Responsibility |
| --- | --- |
| `layout.blood` | Checked power-of-two alignment, `RowLayout` 2D texture pitch math, `copy_rows`, `next_cap_pow2`, and `DeviceBox` clipped device-pixel boxes. |
| `lease.blood` | Exact-fence, generational `LeaseTracker` (`ResourceId`, `Fence`) stamped with a caller-supplied tracker `epoch`, separating slot reuse from deferred release under out-of-order completion. |
| `ring.blood` | `FrameRing`: N-slot per-frame bump allocator tracking unique busy fences and idle-only growth, decoupled from GPU buffer pointers. |
| `cache.blood` | `CacheKey` (streaming domain-separated 128-bit BLAKE3), bounded `LruIndex` with optional byte budget, and 48-byte `CacheHeader` binary-cache envelope. |
| `handles.blood` | Linear handles (`Buffer`, `Texture`, `TextureView`, `Shader`, `Pipeline`, `ComputePipeline`, `BindGroup`, `BindGroupBuilder`, `Encoder`, `ComputePass`, `RenderPass`, `RenderPassBuilder`, `CommandBuffer`, `Sampler`, `QuerySet`, `Surface`, `PipelineCache`, `Semaphore`), usage masks (including `TEX_TRANSIENT`), `TextureDesc.mip_extent`, descriptors, and `Error`. |
| `descriptors.blood` | Copyable pipeline, sampler, depth/stencil (with depth bias), blend, vertex-layout, viewport, barrier, query, `MathMode`, `SpecConstant`, `DeviceMemoryBudget`, and device-capability descriptors with pull-only validation, explicit indirect-argument layouts, `TextureRegion` / `TextureViewDesc` validation, `BindingSlotMode`, and depth-only pipeline validation. |
| `bridge.blood` | Raw-handle bridge (`Issuer`, `mint_*` / `peek_*` / `unwrap_*`) translating backend raw IDs into unforgeable linear handles; issuer bit 63 stays clear so IDs never collide with `Gpu.Sim` issuers. |
| `service.blood` | Capability-safe `service Gpu` contract with typestate encoder/pass transitions, explicit `Fence` submission, samplers, extended/depth-only/cached pipelines with specialization constants, pipeline caches, memory budgets, texture views, region copies, dynamic bindings, push constants, indirect draws/dispatches, multi-attachment and view render builders, barriers, and timestamp queries. |
| `extensions.blood` | `NativeSurface` (phantom-tagged `std.ffi.Ptr` surface creation), `Swapchain` (safe lifecycle), and `Interop` (sealed linear `ExternalHandle` across textures, buffers, queues, and semaphores with `from_*`, `borrow`, `into_parts`, and `release_external`). |
| `sim/sim.blood` (with `sim/{ops,state}.blood`) | Sealed multi-service `Gpu.Sim` layer (`provide { Gpu.Sim }` supplies `Gpu`, `SimGpuTape`, `NativeSurface`, `Swapchain`, and `Interop`) with automatic `SIM_ISSUER_TAG`-tagged issuer IDs, fault injection, deferred fences, device loss, canonical `SimOp` tracing, texture-view tracking/aliasing, mip/layer/z region copies, transient attachment load/store rules, and import-time snapshot buffer/semaphore interop. |

## Conventions

- All alignment arguments must be non-zero powers of two (`WEBGPU_ROW_ALIGN = 256`,
  `WEBGPU_COPY_ALIGN = 4`). Invalid alignments, overflows, and non-finite coordinates fail closed
  with `.None` / `false` rather than wrapping or trapping. `RowLayout` and `DeviceBox` keep their
  fields private so invariants hold on every value.
- Pass a fresh monotonic `epoch` whenever creating a new `LeaseTracker` so delayed callbacks from
  a prior incarnation sharing `device_gen` cannot retire or release new leases.
- `LeaseTracker` and `FrameRing` never assume GPU completions arrive in submission order; callers
  match exact `(epoch, device_gen, serial)` `Fence` values.
- `LruIndex.insert` never evicts implicitly: check `peek`/`touch` for a miss first (so a duplicate
  key never displaces an existing entry), then loop on `next_evict`, retire the underlying GPU
  resource (destroying it only after `LeaseTracker.reclaim` confirms no fence still holds it),
  call `remove`, and call `insert`.
- `TEX_TRANSIENT` textures use exactly `TEX_RENDER_ATTACHMENT | TEX_TRANSIENT` with one mip and
  reject `LoadOp.Load` / `StoreOp.Store` and resolve targets. `SimTex.data` lays storage out
  mip-major then slice, keeping mip 0 at byte offset 0 so whole-texture copies stay identical.

## Queue, coordinates and diagnostics

- Vertex shaders use Y-up normalized device coordinates (X/Y in `[-1, 1]`, Z in `[0, 1]`).
  Positive Y maps toward the top of the image. Viewports and scissors use top-left pixel
  coordinates. Vulkan uses negative viewport height (`VK_KHR_maintenance1`, core in 1.1).
- Stored writes are visible between passes in submission order. Use `compute_barrier` between
  dependent dispatches within one compute pass. It cannot synchronize invocations inside a dispatch.
- `write_buffer` is queue ordered and may block on earlier submissions. Commands recorded but
  still unsubmitted observe the new contents. With `SimGpuTape.set_auto_complete(false)`, writes
  and reads on buffers referenced by pending submissions fail with `InvalidUsage` until their
  fences complete.
- Query `Gpu.format_features` for per-format hardware support, `Gpu.capabilities` for compute
  limits, and `Gpu.memory_budget` for live device memory headroom. Portable descriptor validation
  still applies. `Gpu.compile_shader_with` accepts a `ShaderDesc` with an optional label and
  `math_mode` (`.Strict` by default; `.Fast` permits backend fast-math on source formats).
