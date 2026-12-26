# Additional permission under GPLv3 section 7: Sony EGL/GLES linking

For original musicOS-authored code offered under GPL-3.0-or-later in
`player/` (excluding the MIT-licensed SDK and wire subtrees, and including
`player/platform/` shared with `bootui`), and `panel_geometry.h`,
their respective copyright holders grant the following additional
permission under section 7 of GNU GPL version 3:

> As a special exception, you have permission to link or combine this
> GPL-covered musicOS code with the Sony-supplied EGL/OpenGL ES implementation
> provided on supported Sony Walkman devices, including its `libEGL.so`,
> `libGLESv2.so` and `libMali_linux.so` libraries, and to convey the
> resulting executable or combined work, provided you comply with the
> applicable GPL requirements for the GPL-covered musicOS code and with
> the separate license terms of all other components.
>
> This additional permission grants **no right to redistribute Sony's
> libraries, firmware, calibration data or other proprietary assets**, nor
> does it grant a license to patents controlled by Sony or other third
> parties.
>
> If you modify this GPL-covered musicOS code, you may extend this exception
> to your version, but you are not obliged to do so. If you do not wish to
> do so, delete this exception statement from your version.

This exception is limited to the **named graphics implementation**. It is
not an exception for proprietary codecs, DSP components, Bluetooth stacks,
or firmware images. It only covers works whose copyright holders authorized
it: it **cannot** override license terms of incorporated third-party code.

At build time, musicOS uses link-only EGL/GLES stubs; at runtime, it uses
Sony libraries already present on the user's device (p19 `/system`).
The exception clarifies a GPL linking boundary but is not permission to
package or publish those Sony binaries.

**Before distributing a release** the project must audit the provenance of
GPL-covered files and ensure the copyright holders can grant this exception.
See [LICENSE.md](../LICENSE.md) and [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
