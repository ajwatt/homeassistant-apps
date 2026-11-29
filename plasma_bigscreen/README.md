# Plasma Bigscreen for Home Assistant OS

Experimental app for a Raspberry Pi 4 running 64-bit Home Assistant OS
with the KMS graphics driver enabled. The Supervisor builds the image on the
Pi using Debian Forky's ARM64 `plasma-bigscreen` package.

## Install and try it

1. In Home Assistant, go to **Settings → Apps → Install app → ⋮ →
   Repositories** and add the URL of this GitHub repository.
2. Select **Plasma Bigscreen** from the **Plasma Bigscreen for Home Assistant**
   section of the app store.
3. Open **Plasma Bigscreen** and select **Install**. Leave **Start on boot**
   off for the first test. The app uses Supervisor's video access and can
   be tried with **Protection mode** enabled.
4. Turn on HDMI-CEC on the TV, select the Pi's HDMI input, then select
   **Start** on the app page. The log lists the HDMI connectors and, when
   available, the CEC adapter the app is listening on.
5. Test arrows, OK, Back, and Home in Bigscreen. Select **Stop** on the app
   page to release the display and check whether the HAOS console returns.

## USB keyboard and mouse

Plug the keyboard, mouse, or USB receiver into the Pi. In the app's
**Configuration** tab, add the keyboard and/or mouse to `input_devices`,
then save and restart the app. Choose the matching `…-event-kbd` and
`…-event-mouse` entries when available. A combined receiver may show
separate entries for the keyboard and mouse. Leave the list empty when
you only want to use HDMI-CEC.

Keep Protection mode enabled. Home Assistant grants access to the devices
selected in the list. Connect them before starting the app. If a selected
device is disconnected and the app fails to start, reconnect it or remove
it from the list. **Esc** goes back, **Enter** selects, and the
**Windows/Super** key opens Bigscreen's home overlay.

## HDMI-CEC

`cec_device` defaults to `auto`, which tries the Pi's first connected CEC
adapter. Choose `cec0` or `cec1` explicitly if two screens are connected.
Use `off` to test HDMI startup with CEC disabled. Restart the app after
changing the option.

If your TV keeps Back or Home for its own menus, enable
`cec_ok_hold_navigation` and restart the app. A tap of **OK** still selects.
Hold **OK** for about one second, then release it to go Back. Hold **OK**
for at least 1.5 seconds, then release it to open Bigscreen's home overlay.
This depends on the TV forwarding how long **OK** was held.

The app uses libCEC for TV-specific compatibility, including LG SIMPLINK.
When CEC is enabled, starting the app can switch the TV to the Pi's HDMI
input or wake the TV. The app log records the detected TV vendor ID and
the first remote button it receives.

If the remote still does not respond, enable `cec_debug` in the app
configuration, restart it, and press the arrows and OK. The log will show
the sender, destination, and opcode of each CEC message delivered to the
app, plus decoded button codes and durations. Turn `cec_debug` off after
collecting the log.

The CEC bridge translates arrows to arrow keys, OK to Enter, Back to Escape,
and CEC root/contents menu to the Meta key for Bigscreen's home overlay. It
sends keys to the private KWin session over Wayland. This works independently
of the kernel's virtual keyboard device. Stop other software that owns the
same CEC adapter if the app reports a conflict.

If the screen stays blank, check the app log for a DRM or KWin error and
stop any other app using the Pi's HDMI output before trying again. If
Bigscreen displays but the remote is idle, check the CEC line in the log
and restart with the TV on the Pi's HDMI input.

This first version covers the launcher and remote navigation. HDMI audio and
media playback have not been configured or tested.

- [Home Assistant app repository installation](https://contributors.home-assistant.io/apps/guides/repository/#add-a-repository-to-home-assistant)
- [Debian ARM64 package](https://packages.debian.org/forky/arm64/plasma-bigscreen)
