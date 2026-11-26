# ultracap

Low-latency HDMI capture-card viewer for Linux/Wayland.

- V4L2 `mmap` capture with latest-frame-only replacement
- Vulkan compute YUV -> RGB, no CPU color conversion
- SDL3 window, ImGui overlay, PipeWire-backed audio passthrough
- FPS, capture->ready latency, USB/copy/render stages, dropped frames
- Always-on viewer: runs with no capture card plugged in
- Hot-plug detection and automatic reconnect by device identity

## Build

Dependencies (Arch/CachyOS):

```bash
sudo pacman -S base-devel cmake sdl3 vulkan-icd-loader vulkan-headers glslang imgui libudev
```

`imgui` and `Vulkan-Headers` are also fetched by CMake if not installed, so a
network connection is needed on the first configure. `libudev` is optional; if
it is missing, ultracap falls back to polling `/dev/video*`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/ultracap
```

Useful flags:

- `--device /dev/video2` override the configured capture device for this run
- `--device none` start in idle/test-pattern mode
- `--no-audio` disable passthrough for this run

## Always-on behavior

ultracap opens the window, renderer, settings, and stats before any capture
device is available. It never silently opens a webcam in `auto` mode; webcams
stay visible in settings so you can choose one manually if you really want to.

Device resolution order:

1. `none`: idle mode. No device is opened; only the animated test pattern is shown.
2. The remembered device identity (`usb:VID:PID:SERIAL`, or bus/name fallback).
3. An explicitly configured `/dev/videoN` path.
4. `auto` / first launch: the first capture-card-like device only.

Choose **None — idle test pattern only** in settings (`F1` -> Video -> Capture
device) to run it like a screen saver. In idle mode, hot-plug events are ignored:
plug in a card and it will stay idle until you select a device. Use **Auto —
capture cards only** to let a matching card start automatically.

The identity is saved in `video_device_id` in
`~/.config/ultracap/config.ini`. If that exact card is unplugged, ultracap
waits instead of silently switching to a webcam. When a matching card is
plugged back in, capture and audio restart automatically. If you want to use a
different currently-connected device, open settings (`F1`), pick it in the
Capture device list, and press **Use this device**.

`Idle` means no device is selected and the test pattern is running. `No signal`
means a device is open but frames have stopped arriving. `Waiting for capture
card` means no usable device is currently selected or connected.

## Source setup

1. Connect the source device to the capture card HDMI input.
2. Disable HDCP on the source device if required.
3. Set the source output to a supported resolution and color format.
4. Plug the capture card into a USB 3 port.
5. Control the source with its own controller or remote.

Hotkeys: `F1` settings, `S` stats, `F` fullscreen, `M` mute, `Q` quit.

## Latency display

`capture→ready` is measured from the V4L2 buffer timestamp to the frame being
submitted to the GPU. It excludes the source device's own render latency and
the capture card's internal processing. `→present call` is queue-submit to
present call, not true glass-to-glass time; compositor scanout is not included
yet.
