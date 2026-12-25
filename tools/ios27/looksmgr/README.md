# looksmgr

A small app by [danstronics](https://github.com/danstronics/ios27-s9plus-exynos) (MIT, the icon is his drawing too): Liquid Glass
(Clear, Half, Tinted), Reduce Transparency and Reduce Motion on one page. They change at once. Reduce Transparency takes the live
blurs away, which are the most work for the GPU. iOS's own Settings can set the same three.

Optional and off: `ENABLE_LOOKSMGR=1` when the root is built (step `98-looksmgr`). As a tool, in a root shell:
`looksmgr get`, `looksmgr set motion|solid 0|1`, `looksmgr set tint 0..1`.

**The screen's size.** On the author's port the app also switches between 828 x 1702 and 1170 x 2406 with a restart. That needs
his kernel, which reads `/private/var/db/hakios-screen` as it starts, changes the canvas and deletes MobileGestalt's cache when the
size is another one. Ours takes the size from the boot image's line (`sweetfb_lw=`, `sweetfb_lh=`), so the app does not show that part:
it asks for `kern.hakios.screen_w` first.

Tested by its author on one S9+ (iOS 27.2.1), not by us. Here it is built with `-Wall -Werror` and nothing more.
