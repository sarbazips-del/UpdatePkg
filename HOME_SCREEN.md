# PS5 Home Screen shortcut

On PS5 builds, Onix Hub now attempts to register a small web-shortcut title on the
console Home Screen after the HTTP server has successfully bound its port.

- Title ID: `ONIXH0001`
- Display name: `Onix Hub`
- Icon source: `assets/app_icon_512.png`
- Launch target: `http://127.0.0.1:<actual-bound-port>/`

The shortcut metadata is refreshed when the selected HTTP port changes. This is
important because Onix Hub tries port 9021 first and may select a later port when
9021 is occupied. The shortcut therefore follows the port selected for the
current run rather than assuming 9021.

## Important limitations

- The tile is a browser/deeplink shortcut, not a native copy of the Onix Hub
  payload and not a payload autoloader.
- The Onix Hub ELF must still be loaded after a reboot (manually or through an
  independently configured autoloader). Launching the tile while the HTTP
  server is not running cannot start the payload.
- Registration uses the PS5 AppInstUtil Shell refresh path used by existing
  homebrew shortcut installers. If registration fails, the error is logged and
  the HTTP server continues running.
- The CI build can validate compilation, but only a real PS5 can confirm that
  Shell displays and launches the tile correctly. Firmware-specific behavior,
  including PS5 firmware 13.60, remains subject to physical testing.
