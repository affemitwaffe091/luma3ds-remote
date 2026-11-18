/*
*   Remote control server for Rosalina (unofficial addition, not part of upstream Luma3DS).
*   Licensed under the GPLv3, like the rest of Luma3DS.
*
*   TCP port 4955. Requires /luma/remote.cfg on the SD card:
*       password=<at least 4 characters>
*       autostart=1        (optional: start automatically once Wi-Fi is up)
*/

#pragma once

#include <3ds/types.h>

#define REMOTE_CONTROL_PORT     4955
#define REMOTE_CONTROL_CFG_PATH "/luma/remote.cfg"

extern bool remoteControlEnabled;

// Called once from main(): starts the server thread if remote.cfg contains autostart=1.
void RemoteControl_BootStart(void);

Result RemoteControl_Start(void);
void RemoteControl_Stop(void);

// Rosalina menu entry (Miscellaneous options).
void RemoteControl_MenuToggle(void);
