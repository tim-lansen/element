# Element Multi-Device Fork

This fork extends Element with multi-device audio routing, system-wide virtual audio cables, and additional built-in delay processors. It is based on the current upstream codebase and retains its multithreaded rendering and audio-device monitoring.

## Multi-device audio

The **Element Multi-Device** audio backend combines several physical and virtual devices into one aggregate device.

- Input sources and output sinks are selected independently.
- Devices using different backends can run in the same graph, including ASIO, WASAPI, and DirectSound on Windows. Platform-native backends remain available on other operating systems.
- Each device can use its own input and output channel selection.
- Sample-rate conversion and buffering are provided for devices that do not share the master device's format or callback size.
- An unavailable device does not prevent the remaining devices from running.

The multi-device configuration is exposed in **Preferences → Audio** when the aggregate backend is active.

## Audio devices in graphs

Every configured source and sink is represented separately in the graph instead of being hidden behind one generic input node and one generic output node.

- The number of ports on each node matches the corresponding device's channel count.
- Long operating-system device names are shortened for readability.
- Input nodes are placed at the top of the graph and output nodes at the bottom, with automatic placement that avoids overlaps.
- Missing devices are outlined in red and disabled devices in orange. Their configuration remains available so it can be restored when the device returns.
- Virtual-cable endpoints use the cable name with an `in` or `out` suffix.

## Virtual audio cables

**Preferences → Virtual Cables** manages system-wide audio endpoints independently from graph routing. Creating a cable does not automatically add it to the current graph; its input and output can be enabled separately in **Preferences → Audio**.

Two cable backends are available:

- **ASIO cables** expose a user-mode ASIO driver that other ASIO applications can open.
- **WASAPI cables** use the included Windows audio driver and expose capture and render endpoints to Windows applications.

Cables support configurable names and channel counts from 1 to 256. The preferences page also discovers Element cables that are already installed in the system. WASAPI endpoint names use the `Element in NN` and `Element out NN` convention.

WASAPI cables support signed PCM at 22050, 44100, 48000, and 96000 Hz with 16, 24, or 32 bits per sample. Audio is converted to interleaved 32-bit float inside the cable. Independent render and capture rates use linear resampling with a buffer-adaptive rate correction of up to 1%, limiting long-term clock drift without allocating memory in the streaming path. Simultaneous streams in the same direction must use the same format. ASIO cables retain their float32 transport and accept the same four requested rates in addition to the previously supported rates.

The WASAPI driver source is located in `drivers/ElementVirtualCable`. Building it requires the Windows Driver Kit. Installing the driver requires administrator privileges and an appropriately trusted signature; test-signed packages require Windows test-signing mode.

## Built-in delay processors

Four internal processor variants are registered in the plugin list:

- Delay 1ch
- Delay 2ch
- Delay 4ch
- Delay 6ch

Each variant provides a delay from 0 to 5 seconds. The delay can be adjusted with the slider or entered directly as a numeric value.

## Configuration and recovery

Aggregate devices and the virtual-cable catalogue are stored in the `ELEMENT_DEVICES` settings format, currently version 2. Standard audio-device fields are included so the upstream device monitor can persist and restore the aggregate device. Legacy aggregate settings are migrated where possible.

The fork also includes automated tests for aggregate routing, mixed backends, cable configuration and registration, sample-rate conversion, graph endpoints, delay processing, and device-monitor integration.
