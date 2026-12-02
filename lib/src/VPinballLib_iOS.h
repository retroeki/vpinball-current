// license:GPLv3+

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void VPinball_SetIOSStartupHandler(void (*handler)(void* window));

// Starts SDL inside a host app that owns the app lifecycle. Call once, on the main thread,
// after setting the startup handler. Returns 0 on success.
int VPinball_IOSStart(void);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace VPinballLib {

bool InitIOS(void* pWindow);

}
#endif
