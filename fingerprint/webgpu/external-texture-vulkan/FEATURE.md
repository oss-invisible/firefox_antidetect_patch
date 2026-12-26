# fingerprint/webgpu/external-texture-vulkan

Category: backport, spoof
Prefs: none read directly
Test: gtest StealthWebGPUExternalTexture.* (gfx/tests/gtest/TestStealthWebGPUExternalTexture.cpp, calling gfx/wgpu_bindings/src/stealth_external_texture.rs; the SPIR-V the shaders compile to), wrapper:tests/test_webgpu_external_texture_e2e.py::test_an_imported_video_frame_is_sampled_with_its_colours_on_every_os_e2e (a VideoFrame imported, sampled and read back: binding and sampling on the real device)

## What it does

Every Linux host runs WebGPU on Vulkan, and Windows on D3D12. The vendored wgpu (4fe54b02)
has external textures on D3D12 only: without this folder on Linux `GPUDevice.importExternalTexture` exists but
every external texture and every bind group layout with one fails validation
(Features::EXTERNAL_TEXTURE missing), and a `texture_external` in a shader would
abort the GPU process at the SPIR-V writer's `unimplemented!()`. A page could tell.

The folder carries what upstream wgpu's Vulkan external-texture work has beyond that revision
(BACKPORT.json: the WIP SPIR-V lowering and its prerequisites), with our fixes to the WIP where it
panics, writes invalid SPIR-V, or computes otherwise than the HLSL helpers D3D12 runs (rounding,
chroma scaling, clamp, plane-count default). The merged binding support and the wgpu-core fixes that
come with exposing the feature are already in the revision (`contained_in` in BACKPORT.json).

Upstream code is category `backport`: it is not ours, so it has no hook budget. It is
carried as the 33 commits in `commits/` (15 upstream picks, 12 fixes of ours, 6 test-only
commits that are not replayed), listed in BACKPORT.json and replayed on the revision the
tag vendors ([port-04](../../../docs/decisions/port-04-backport-as-commits.md)): `hooks.patch`
(its vendored part, checksum lines included) is what the
replay produces, and `check --against <tag>` fails when it is not. The commits the
revision already has are dropped and recorded in `contained_in`; the whole folder is dropped
when Mozilla vendors a wgpu that has the feature (`drop_when`).

## Hooks in Mozilla files

- `gfx/wgpu_bindings/src/lib.rs` (the module list after RawString): Declares our module with the function the gtest StealthWebGPUExternalTexture calls; the module is ours.
- `third_party/rust/naga/.cargo-checksum.json` (the hashes of the files the backport changes, hard): Cargo verifies vendored crates against these hashes; each changed or added file of the crate has its new sha256.
- `third_party/rust/naga/src/back/spv/block.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/helpers.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/image.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/index.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/mod.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/ray/hit_object.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/ray/mod.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/ray/pipeline.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/ray/query.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/naga/src/back/spv/writer.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.
- `third_party/rust/wgpu-hal/.cargo-checksum.json` (the hashes of the files the backport changes, hard): Cargo verifies vendored crates against these hashes; each changed or added file of the crate has its new sha256.
- `third_party/rust/wgpu-hal/src/vulkan/adapter.rs` (upstream wgpu code (see BACKPORT.json), hard): Upstream wgpu's Vulkan external-texture code, as BACKPORT.json lists it, on the vendored 4fe54b02.

## Our own files

- `gfx/tests/gtest/TestStealthWebGPUExternalTexture.cpp`
- `gfx/wgpu_bindings/src/stealth_external_texture.rs`

## Shape

chosen: hooks=2 files=15 removed=348 conflicts=0; leave the defect: hooks=0 files=0 removed=0 conflicts=0; why without it `GPUDevice.importExternalTexture` exists on a Linux host but every external texture fails validation, so a page reads an error where the retail browser on Windows gets a texture, and video in WebGPU does not work.

The other shape touches no Mozilla file. The wgpu that Firefox vendors (`third_party/rust/wgpu-hal/src/vulkan/adapter.rs`, `third_party/rust/naga/src/back/spv/image.rs`) has no external textures on Vulkan: there is no pref or hook point that provides them, the code has to be in the vendored crates, taken from upstream wgpu commits plus our fixes. The folder is dropped when Mozilla vendors a wgpu that has it.
