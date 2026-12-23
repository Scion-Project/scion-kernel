# The camera core: what every phone's camera driver shares

iOS's capture stack does not talk to a sensor. It reads finished RAW10 frames from `/dev/hakios-camera` and makes the picture
itself (`userland/src/camera_device.c`, `camera_isp.c`; [ios27/CAMERA.md](ios27/CAMERA.md)). So a camera driver here has two halves, and only the lower one
knows the phone:

| half | where | what it does |
|---|---|---|
| the core | `drivers/camera/core/` | the character device, who may open it, the frame's header, RAW10 packing, turning the picture and its colour order, the ring of frames, waiting for a newer one, exposure and gain asked for by the program and how long that lasts, stopping when nobody reads |
| the back end | `drivers/camera/exynos/starlte/`, `drivers/camera/exynos/star2lte/` | supplies, clocks, sensor, link, the DMA that puts a frame in memory, the lens |

`CONFIG_HAKIOS_CAMERA_CORE` builds the core. By itself it makes no device node and touches no hardware.

## What a back end gives

`struct cam_backend` in `hakios.camera_core.h`, handed to `hakios_camera_node_make()`:

- `programs`: the names of the programs that may open the node. The S9 and the S9+ keep the lists they had, which differ.
- `over()`: the camera has stopped for good, so a waiting reader is told so.
- `look()`: where a slot's pixels are, how long a line is, how the picture has to be turned, and whether the memory is cached.
- `still_good()`: asked after the copy. A slot the DMA has since written again is not given to the reader.
- `sensor()` and `focus()`: the program picks a camera or a lens position.

Its frame thread or interrupt calls `cam_ring_begin()` when a stream starts, `cam_ring_publish()` for each finished frame and
`cam_ring_end()` or `cam_ring_fail()` when it stops. `cam_ring_wanted()` says whether anybody is still reading.

## Tests

`tools/camera-core-test.sh` builds the core's two files on the host with the address and undefined-behaviour sanitizers, against a
back end that ends frames while a reader waits and while it copies. It then breaks the code in thirty ways, one at a time, and
each must be caught.

`tools/camera-seq/compare.sh` runs the S9's driver against a recorded model of its hardware before and after a change and compares every
register access. All fifteen scenarios were the same before and after the core was taken out of the S9's driver. That model
does not read `/dev/hakios-camera`; the test above does. The S9+'s files have no such model: they were compiled only.

**Not run on a phone since the split.** The next S9 kernel should be checked with the Camera app: preview, a photo, front and rear.
