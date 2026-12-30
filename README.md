# Mahdiisdumbs Render Engine

A Windows C++20 rendering-engine project using Direct3D 12, DirectXMath, Dear ImGui, Assimp, and stb_image.

## Current capabilities

- Direct3D 12 device, queue, swap chain, command list, and fence setup.
- Depth buffer and depth testing.
- External HLSL shaders in `shaders/BasicVS.hlsl` and `shaders/BasicPS.hlsl`.
- Rotating fallback cube with WASD movement and right-mouse look.
- ImGui controls and importer window (optional at runtime).
- Assimp model import for formats supported by the bundled Assimp build. Imported mesh geometry is combined and uploaded to GPU-readable buffers.
- PNG/JPEG/BMP/TGA texture loading through stb_image, D3D12 texture upload, SRV creation, and shader sampling.
- Color-picker tint applied to rendered geometry.

## Requirements

- Windows 10 or newer.
- Visual Studio 18 with the v145 C++ toolset and the C++ desktop workload.
- Windows 10/11 SDK.
- A GPU and driver supporting Direct3D 12.
- The bundled x64 Assimp import library/runtime included in this repository.

The supplied Assimp `.lib` and runtime DLL in `libs/assimp/bin` are x64 binaries. Assimp import is enabled for x64 project configurations. The Win32 configurations build without Assimp support.

## Build

1. Open `Mahdiisdumbs-Render-Engine.slnx` in Visual Studio.
2. Select **x64** and **Debug** or **Release**.
3. Build the solution.
4. Run the generated executable.

The project uses repository-relative include and library paths. Its post-build step copies the HLSL files into the executable output directory and copies the bundled Assimp runtime DLL for x64 builds.

If the Assimp DLL is updated or replaced, make sure its version matches the supplied `assimp.lib`.

## Controls

- `W`, `A`, `S`, `D`: move camera.
- Hold right mouse button and move mouse: look around.
- `Shift`: move faster.
- `U`: toggle UI input mode.
- `F1`: show/hide controls.
- `Ctrl+O`: import a model.
- `Ctrl+T`: load a texture.
- `Ctrl+I`: show/hide importer.
- `Ctrl+Alt+C`: show/hide color picker.

## Notes and known limitations

- Skeletal animation playback, embedded Assimp textures, multiple material assignments, mipmap generation, and drag-and-drop are not implemented yet.
- The current renderer draws one imported combined mesh with a single texture slot.
- Swap-chain render targets and the depth buffer are recreated when the window is resized.
- The generic `Renderer` declaration is retained as an unused future abstraction. The active implementation is `DX12Renderer`.
- GPU upload heaps are used for imported mesh buffers to keep the first implementation simple. A production renderer should use default-heap buffers and a reusable upload system.
- This archive has been source-reviewed, but it has not been compiled or run in a Windows/Visual Studio environment here. Build and test it locally, then share the exact compiler or D3D12 debug-layer output for any remaining issues.
