# HardwareScope 2.0.17

- Adds the build version beneath the app name.
- Includes the reconciled sensor, FPS, graph, and profile improvements and GPU hotspot monitoring from the 2.0.16 candidate.
- Checks hardware-access prerequisites before replacing an existing installation. A failed check leaves existing app files and service registration intact.
- Prevents Windows loader error dialogs from blocking silent runtime checks; checks time out after 20 seconds.
- Adds release verification through the previously shipped updater, settings preservation, relaunch, and the public update download path.

This release remains unsigned. Windows may display an unknown-publisher warning.
