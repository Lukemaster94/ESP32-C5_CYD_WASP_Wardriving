# Security Policy

## Supported Versions

Security fixes are applied to the latest code on the `master` branch.

| Version | Supported          |
| ------- | ------------------ |
| latest on `master` | :white_check_mark: |
| older tags / forks | :x:                |

## Reporting a Vulnerability

This project has no issue tracker at the moment. If the
problem is in W.A.S.P. as well, which this project is based on, please tell [its author](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving/issues) too.

- Describe the issue, affected components, and steps to reproduce.
- Do not include live credentials, API tokens, or personal data in the report.

There is no bug-bounty program; coordinated disclosure is appreciated.

## Known Security Considerations

- **Secrets on the SD card:** home WiFi password, WiGLE token, WDGWars key and home zone are stored in plain text in
  `/wasp.cfg` on the SD card of the Nest. Replace the keys if the card gets lost, and never commit this file (see `.gitignore`).
- **Setup by phone:** the WiFi `HORNET-Setup` is open only while the setup screen runs, for 10 minutes at most, with a new
  password every time. The form never shows saved passwords or keys.
- **Radio between scanners and Nest:** it is not encrypted. Anyone nearby can read the finds or send false ones.
- **Updates by radio:** a scanner takes firmware only from the first Nest it met after flashing by USB, and checks its
  signature. This first contact hands over the key unencrypted, so do it at home.
- **Access point from W.A.S.P.:** the firmware can still open one for file transfer. It is off, and this project does not need it.
  If you switch it on with `apSsid` anyway, set your own `apPsk` and `uploadToken`, because the defaults are public.
