/*
 * configure_hidhide.c — Standalone HidHide configuration tool
 *
 * Talks to the HidHide kernel driver via its control device (\\.\HidHide)
 * using DeviceIoControl. No external libraries needed — pure Win32.
 *
 * HidHide must be installed (run install_hidhide.bat).
 * Driver docs: https://docs.nefarius.at/projects/HidHide/API-Documentation
 *
 * Build: see build_configure_hidhide.bat
 * Usage: configure_hidhide.exe <command> [args]
 *
 * Commands:
 *   status                          Show if HidHide driver is installed/running
 *   list                            List hidden devices (blacklist) + whitelisted apps
 *   list-devices                    List all HID devices + their instance IDs (from SetupAPI)
 *   hide <instance-id>              Hide a device from all apps except whitelist
 *   unhide <instance-id>            Unhide a device
 *   unhide-all                      Unhide all devices
 *   whitelist <exe-path>            Add an exe to the whitelist
 *   unwhitelist <exe-path>          Remove an exe from the whitelist
 *   whitelist-clear                 Remove all apps from whitelist
 *
 * Device Instance IDs look like: HID\VID_045E&PID_028E\7&1A2B3C4D&0&0000
 * Get them from: TreadVR.exe --list (the "HID:" line)
 *
 * Examples:
 *   configure_hidhide.exe status
 *   configure_hidhide.exe list
 *   configure_hidhide.exe hide "HID\VID_046D&PID_C52B\6&2C3B4D5E&0&0000"
 *   configure_hidhide.exe whitelist "C:\Users\me\Desktop\TreadVR\build\TreadVR.exe"
 *   configure_hidhide.exe unhide-all
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <setupapi.h>
#include <devguid.h>
#include <initguid.h>
#include <hidsdi.h>
#include <cfgmgr32.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "cfgmgr32.lib")

#define HIDHIDE_CONTROL_DEVICE L"\\\\.\\HidHide"

/* HidHide IOCTL codes — from the official .NET API source
 * (Nefarius.Drivers.HidHide HidHideControlService.cs).
 *
 * Device type: 32769 (0x8001) — NOT FILE_DEVICE_UNKNOWN
 * Access: FILE_READ_DATA (0x0001) — NOT FILE_ANY_ACCESS
 * Method: METHOD_BUFFERED (0)
 *
 * CTL_CODE(DeviceType, Function, Method, Access) =
 *   (DeviceType << 16) | (Access << 14) | (Function << 2) | Method
 */
#define HIDHIDE_DEVICE_TYPE     32769
#define HIDHIDE_FILE_READ_DATA  0x0001

#define IOCTL_GET_BLACKLIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2050, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)
#define IOCTL_SET_BLACKLIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2051, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)
#define IOCTL_GET_WHITELIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2048, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)
#define IOCTL_SET_WHITELIST   CTL_CODE(HIDHIDE_DEVICE_TYPE, 2049, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)
#define IOCTL_GET_STATUS      CTL_CODE(HIDHIDE_DEVICE_TYPE, 2052, METHOD_BUFFERED, HIDHIDE_FILE_READ_DATA)

/* Open the HidHide control device. Returns INVALID_HANDLE_VALUE on failure. */
static HANDLE hidhide_open(void) {
    return CreateFileW(HIDHIDE_CONTROL_DEVICE,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* Print a wide double-null-terminated string list (the format HidHide uses
 * for blacklist/whitelist). Each entry is printed on its own line. */
static void print_wide_multi_string(const wchar_t* buf, DWORD bufBytes) {
    if (bufBytes == 0 || buf == NULL || buf[0] == 0) {
        printf("  (empty)\n");
        return;
    }
    const wchar_t* p = buf;
    while (*p) {
        /* Convert wide to UTF-8 for display */
        char utf8[1024];
        WideCharToMultiByte(CP_UTF8, 0, p, -1, utf8, sizeof(utf8), NULL, NULL);
        printf("  %s\n", utf8);
        p += wcslen(p) + 1;
    }
}

/* Get and print the blacklist (hidden devices). Returns 0 on success. */
static int cmd_list_blacklist(HANDLE h) {
    DWORD bytesReturned = 0;
    /* First call to get required size */
    DeviceIoControl(h, IOCTL_GET_BLACKLIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) {
        printf("Hidden devices (blacklist):\n");
        printf("  (empty)\n");
        return 0;
    }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) { fprintf(stderr, "Out of memory\n"); return 1; }
    DWORD actualSize = bytesReturned;
    if (!DeviceIoControl(h, IOCTL_GET_BLACKLIST, NULL, 0, buf, actualSize, &bytesReturned, NULL)) {
        fprintf(stderr, "IOCTL_GET_BLACKLIST failed: %lu\n", GetLastError());
        free(buf);
        return 1;
    }
    printf("Hidden devices (blacklist):\n");
    print_wide_multi_string(buf, bytesReturned);
    free(buf);
    return 0;
}

/* Get and print the whitelist (apps that can see hidden devices). */
static int cmd_list_whitelist(HANDLE h) {
    DWORD bytesReturned = 0;
    DeviceIoControl(h, IOCTL_GET_WHITELIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) {
        printf("Whitelisted apps:\n");
        printf("  (empty)\n");
        return 0;
    }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) { fprintf(stderr, "Out of memory\n"); return 1; }
    if (!DeviceIoControl(h, IOCTL_GET_WHITELIST, NULL, 0, buf, bytesReturned, &bytesReturned, NULL)) {
        fprintf(stderr, "IOCTL_GET_WHITELIST failed: %lu\n", GetLastError());
        free(buf);
        return 1;
    }
    printf("Whitelisted apps:\n");
    print_wide_multi_string(buf, bytesReturned);
    free(buf);
    return 0;
}

/* Convert a UTF-8 string to a wide double-null-terminated multi-string
 * containing exactly one entry. Caller must free the result.
 * Returns buffer size in bytes (including both null terminators), or 0 on error. */
static DWORD make_single_entry(const char* utf8, wchar_t** outBuf) {
    int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wideLen == 0) return 0;
    /* Buffer needs: wideLen chars + 1 extra null terminator */
    DWORD byteSize = (wideLen + 1) * sizeof(wchar_t);
    wchar_t* buf = (wchar_t*)malloc(byteSize);
    if (!buf) return 0;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, wideLen);
    buf[wideLen] = 0;  /* double-null terminate */
    *outBuf = buf;
    return byteSize;
}

/* SET_BLACKLIST/SET_WHITELIST replace the entire list, so to add one entry
 * we need to: get current list, append new entry, set the combined list.
 * This helper builds a new multi-string that adds `entry` to `existing`. */
static DWORD build_appended_list(const wchar_t* existing, DWORD existingBytes,
                                  const char* entryUtf8, wchar_t** outBuf) {
    int entryWideLen = MultiByteToWideChar(CP_UTF8, 0, entryUtf8, -1, NULL, 0);
    if (entryWideLen == 0) return 0;

    /* Count entries in existing list */
    DWORD existingChars = existingBytes / sizeof(wchar_t);
    DWORD newByteSize = existingBytes + (DWORD)entryWideLen * (DWORD)sizeof(wchar_t);
    /* If existing is non-empty but doesn't have room for the trailing null,
     * we need to handle it. HidHide expects double-null-terminated. */
    if (existingBytes > 0) {
        /* existing already ends with double-null, so we overwrite the second
         * null with our new entry's first char, then add new entry + double-null. */
        newByteSize = existingBytes + (DWORD)entryWideLen * (DWORD)sizeof(wchar_t);
    } else {
        newByteSize = (DWORD)(entryWideLen + 1) * (DWORD)sizeof(wchar_t);
    }

    wchar_t* buf = (wchar_t*)malloc(newByteSize);
    if (!buf) return 0;
    memset(buf, 0, newByteSize);

    if (existingBytes > 0) {
        /* Copy existing without the final null, then append new entry */
        memcpy(buf, existing, existingBytes - sizeof(wchar_t));
        /* Now append new entry at position (existingChars - 1) */
        MultiByteToWideChar(CP_UTF8, 0, entryUtf8, -1,
                           buf + (existingChars - 1), entryWideLen);
        /* Final null is already there from memset */
    } else {
        MultiByteToWideChar(CP_UTF8, 0, entryUtf8, -1, buf, entryWideLen);
        buf[entryWideLen] = 0;
    }

    *outBuf = buf;
    return newByteSize;
}

/* Build a list with a single entry REMOVED. Returns new size in bytes
 * (0 means list is now empty). */
static DWORD build_removed_list(const wchar_t* existing, DWORD existingBytes,
                                 const char* entryUtf8, wchar_t** outBuf) {
    if (existingBytes == 0) {
        *outBuf = NULL;
        return 0;
    }

    /* Convert entry to wide for comparison */
    wchar_t entryWide[1024];
    MultiByteToWideChar(CP_UTF8, 0, entryUtf8, -1, entryWide, 1024);

    /* Walk existing, copy all entries except the matching one */
    /* First pass: count matching entries to compute output size */
    const wchar_t* p = existing;
    DWORD outChars = 0;
    int found = 0;
    while (*p) {
        if (_wcsicmp(p, entryWide) == 0) {
            found = 1;
        } else {
            outChars += (DWORD)(wcslen(p) + 1);
        }
        p += wcslen(p) + 1;
    }
    if (!found) {
        *outBuf = NULL;
        return (DWORD)-1;  /* not found */
    }
    if (outChars == 0) {
        *outBuf = NULL;
        return 0;  /* list now empty */
    }

    /* Second pass: copy non-matching entries */
    wchar_t* buf = (wchar_t*)malloc((outChars + 1) * sizeof(wchar_t));
    if (!buf) return 0;
    wchar_t* dst = buf;
    p = existing;
    while (*p) {
        if (_wcsicmp(p, entryWide) != 0) {
            wcscpy(dst, p);
            dst += wcslen(p) + 1;
        }
        p += wcslen(p) + 1;
    }
    *dst = 0;  /* final double-null */
    *outBuf = buf;
    return (outChars + 1) * (DWORD)sizeof(wchar_t);
}

/* Get current blacklist (as raw buffer). Caller frees. Returns bytes or 0. */
static DWORD get_blacklist(HANDLE h, wchar_t** outBuf) {
    DWORD bytesReturned = 0;
    DeviceIoControl(h, IOCTL_GET_BLACKLIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) { *outBuf = NULL; return 0; }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) return 0;
    if (!DeviceIoControl(h, IOCTL_GET_BLACKLIST, NULL, 0, buf, bytesReturned, &bytesReturned, NULL)) {
        free(buf);
        *outBuf = NULL;
        return 0;
    }
    *outBuf = buf;
    return bytesReturned;
}

static DWORD get_whitelist(HANDLE h, wchar_t** outBuf) {
    DWORD bytesReturned = 0;
    DeviceIoControl(h, IOCTL_GET_WHITELIST, NULL, 0, NULL, 0, &bytesReturned, NULL);
    if (bytesReturned == 0) { *outBuf = NULL; return 0; }
    wchar_t* buf = (wchar_t*)malloc(bytesReturned);
    if (!buf) return 0;
    if (!DeviceIoControl(h, IOCTL_GET_WHITELIST, NULL, 0, buf, bytesReturned, &bytesReturned, NULL)) {
        free(buf);
        *outBuf = NULL;
        return 0;
    }
    *outBuf = buf;
    return bytesReturned;
}

/* Set blacklist to the given buffer. Returns 0 on success. */
static int set_blacklist(HANDLE h, const wchar_t* buf, DWORD bytes) {
    DWORD bytesReturned = 0;
    /* Setting empty list: pass a buffer with just double-null (2 bytes of 0) */
    if (bytes == 0) {
        wchar_t empty[1] = {0};
        if (!DeviceIoControl(h, IOCTL_SET_BLACKLIST, empty, sizeof(empty), NULL, 0, &bytesReturned, NULL)) {
            fprintf(stderr, "IOCTL_SET_BLACKLIST (empty) failed: %lu\n", GetLastError());
            return 1;
        }
        return 0;
    }
    if (!DeviceIoControl(h, IOCTL_SET_BLACKLIST, (LPVOID)buf, bytes, NULL, 0, &bytesReturned, NULL)) {
        fprintf(stderr, "IOCTL_SET_BLACKLIST failed: %lu\n", GetLastError());
        return 1;
    }
    return 0;
}

static int set_whitelist(HANDLE h, const wchar_t* buf, DWORD bytes) {
    DWORD bytesReturned = 0;
    if (bytes == 0) {
        wchar_t empty[1] = {0};
        if (!DeviceIoControl(h, IOCTL_SET_WHITELIST, empty, sizeof(empty), NULL, 0, &bytesReturned, NULL)) {
            fprintf(stderr, "IOCTL_SET_WHITELIST (empty) failed: %lu\n", GetLastError());
            return 1;
        }
        return 0;
    }
    if (!DeviceIoControl(h, IOCTL_SET_WHITELIST, (LPVOID)buf, bytes, NULL, 0, &bytesReturned, NULL)) {
        fprintf(stderr, "IOCTL_SET_WHITELIST failed: %lu\n", GetLastError());
        return 1;
    }
    return 0;
}

/* ============================================================
 * SetupAPI helpers — get the REAL device instance ID that the
 * PnP manager knows about. The HidHide driver validates instance
 * IDs using CM_Locate_DevNode, so the ID must exactly match what
 * the PnP manager returns from SetupDiGetDeviceInstanceId.
 *
 * The HID path from RawInput (\\?\HID#VID_...#...#{guid}) does NOT
 * always match the PnP device instance ID format — composite devices
 * with MI/Col parts can differ. We use SetupAPI to get the exact ID.
 * ============================================================ */

/* List all HID-class devices and their instance IDs.
 * This shows the user the exact format HidHide expects. */
static int cmd_list_devices(void) {
    printf("HID devices (from SetupAPI — these are the IDs HidHide accepts):\n\n");

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devInfo = SetupDiGetClassDevsW(&hidGuid, NULL, NULL,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "SetupDiGetClassDevs failed: %lu\n", GetLastError());
        return 1;
    }

    SP_DEVICE_INTERFACE_DATA interfaceData;
    interfaceData.cbSize = sizeof(interfaceData);
    int index = 0;

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devInfo, NULL, &hidGuid, i, &interfaceData); i++) {
        SP_DEVINFO_DATA devData;
        devData.cbSize = sizeof(devData);

        /* Get the device info data associated with this interface */
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &interfaceData, NULL, 0, NULL, &devData)) {
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) continue;
        }

        /* Get the device instance ID — this is what HidHide expects */
        WCHAR instanceId[512] = {0};
        if (SetupDiGetDeviceInstanceIdW(devInfo, &devData, instanceId,
                sizeof(instanceId) / sizeof(WCHAR), NULL)) {
            char utf8[1024];
            WideCharToMultiByte(CP_UTF8, 0, instanceId, -1, utf8, sizeof(utf8), NULL, NULL);

            /* Get the device description (friendly name) */
            WCHAR desc[256] = {0};
            DWORD propType;
            SetupDiGetDeviceRegistryPropertyW(devInfo, &devData, SPDRP_DEVICEDESC,
                &propType, (PBYTE)desc, sizeof(desc) - sizeof(WCHAR), NULL);
            char descUtf8[256] = {0};
            WideCharToMultiByte(CP_UTF8, 0, desc, -1, descUtf8, sizeof(descUtf8), NULL, NULL);

            printf("  [%d] %s\n", index, descUtf8);
            printf("       %s\n\n", utf8);
            index++;
        }
    }

    SetupDiDestroyDeviceInfoList(devInfo);

    if (index == 0) {
        printf("  (no HID devices found)\n");
    }
    return 0;
}

/* Case-insensitive substring search (strstr is case-sensitive). */
static const char* stristr(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return haystack;
    size_t needleLen = strlen(needle);
    for (const char* p = haystack; *p; p++) {
        if (_strnicmp(p, needle, needleLen) == 0) return p;
    }
    return NULL;
}

/* Try to resolve a potentially-imperfect instance ID to the real one
 * from SetupAPI. The PnP manager normalizes hex to UPPERCASE, but the
 * HID path from RawInput may use lowercase. We match case-insensitively
 * by VID/PID + the unique instance portion, and return the SetupAPI
 * version (which has the correct case that HidHide's CM_Locate_DevNode
 * validation requires).
 * Returns 0 and fills outId if resolved, -1 if not found. */
static int resolve_instance_id(const char* input, char* outId, size_t outIdSize) {
    /* Extract the full "VID_xxxx&PID_yyyy..." portion (up to the second \)
     * for matching. We match case-insensitively. */
    const char* vidStart = stristr(input, "VID_");
    if (!vidStart) return -1;

    /* Find the end of the hardware ID portion (the second backslash) */
    const char* firstSlash = strchr(input, '\\');
    const char* secondSlash = firstSlash ? strchr(firstSlash + 1, '\\') : NULL;
    size_t hwIdLen = secondSlash ? (size_t)(secondSlash - input) : strlen(input);

    /* The unique instance portion is after the second backslash */
    const char* inputInstance = secondSlash ? secondSlash + 1 : "";

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO devInfo = SetupDiGetClassDevsW(&hidGuid, NULL, NULL,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devInfo == INVALID_HANDLE_VALUE) return -1;

    SP_DEVICE_INTERFACE_DATA interfaceData;
    interfaceData.cbSize = sizeof(interfaceData);
    int found = -1;
    char bestMatch[1024] = {0};

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devInfo, NULL, &hidGuid, i, &interfaceData); i++) {
        SP_DEVINFO_DATA devData;
        devData.cbSize = sizeof(devData);
        if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &interfaceData, NULL, 0, NULL, &devData)) {
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) continue;
        }

        WCHAR instanceIdW[512] = {0};
        if (!SetupDiGetDeviceInstanceIdW(devInfo, &devData, instanceIdW,
                sizeof(instanceIdW) / sizeof(WCHAR), NULL)) continue;

        char utf8[1024];
        WideCharToMultiByte(CP_UTF8, 0, instanceIdW, -1, utf8, sizeof(utf8), NULL, NULL);

        /* Case-insensitive match on the hardware ID portion (everything
         * before the second backslash). This handles the COL04/Col04 case
         * difference and the MI_01 portion. */
        if (_strnicmp(input, utf8, hwIdLen) == 0) {
            /* Hardware ID matches. Now check the instance portion
             * (after the second backslash) case-insensitively. */
            const char* devFirstSlash = strchr(utf8, '\\');
            const char* devSecondSlash = devFirstSlash ? strchr(devFirstSlash + 1, '\\') : NULL;
            const char* devInstance = devSecondSlash ? devSecondSlash + 1 : "";

            if (_stricmp(inputInstance, devInstance) == 0) {
                /* Exact match — use this one */
                strncpy(outId, utf8, outIdSize - 1);
                outId[outIdSize - 1] = 0;
                found = 0;
                break;
            }
            /* VID/PID match but different instance — save as fallback
             * in case there's no exact instance match */
            if (found != 0) {
                strncpy(bestMatch, utf8, sizeof(bestMatch) - 1);
                found = 0;
            }
        }
    }

    /* If no exact match but we have a fallback, use it */
    if (found == 0 && outId[0] == 0) {
        strncpy(outId, bestMatch, outIdSize - 1);
        outId[outIdSize - 1] = 0;
    }

    SetupDiDestroyDeviceInfoList(devInfo);
    return found;
}

/* Verify an instance ID using CM_Locate_DevNodeW — the same API the
 * HidHide driver uses internally to validate device instance IDs.
 * This helps diagnose why IOCTL_SET_BLACKLIST returns error 87. */
static int cmd_verify(const char* instanceId) {
    printf("Verifying instance ID: %s\n\n", instanceId);

    /* Convert to wide */
    wchar_t idWide[1024];
    int wideLen = MultiByteToWideChar(CP_UTF8, 0, instanceId, -1, idWide, 1024);
    if (wideLen == 0) {
        printf("  Failed to convert to wide string.\n");
        return 1;
    }
    printf("  Wide string length (incl null): %d chars\n", wideLen);
    printf("  Byte length: %d bytes\n", wideLen * (int)sizeof(wchar_t));

    /* Try CM_Locate_DevNodeW */
    DEVINST devInst;
    CONFIGRET cr = CM_Locate_DevNodeW(&devInst, idWide, CM_LOCATE_DEVNODE_NORMAL);
    printf("  CM_Locate_DevNodeW result: %lu", (unsigned long)cr);
    switch (cr) {
        case CR_SUCCESS: printf(" (SUCCESS) — device node found, devInst=0x%X\n", devInst); break;
        case CR_NO_SUCH_DEVNODE: printf(" (NO_SUCH_DEVNODE) — device not found\n"); break;
        case CR_INVALID_DEVICE_ID: printf(" (INVALID_DEVICE_ID) — ID format is wrong\n"); break;
        case CR_FAILURE: printf(" (FAILURE) — registry/access error\n"); break;
        default: printf(" (other)\n"); break;
    }

    /* Also try with CM_LOCATE_DEVNODE_PHANTOM (includes removed devices) */
    if (cr != CR_SUCCESS) {
        cr = CM_Locate_DevNodeW(&devInst, idWide, CM_LOCATE_DEVNODE_PHANTOM);
        printf("  CM_Locate_DevNodeW (PHANTOM) result: %lu", (unsigned long)cr);
        if (cr == CR_SUCCESS) printf(" (SUCCESS) — found as phantom device\n");
        else printf(" (still not found)\n");
    }

    /* Now try the actual IOCTL with a hand-built buffer — bypasses
     * build_appended_list so we can isolate whether the bug is in
     * buffer construction or in the IOCTL itself. */
    printf("\n  Testing IOCTL_SET_BLACKLIST with single-entry buffer...\n");
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        printf("  Cannot open HidHide control device.\n");
        return 1;
    }

    /* Build buffer: just the ID + double null. entryWideLen includes
     * the first null, so we need entryWideLen+1 chars total. */
    size_t bufBytes = (wideLen + 1) * sizeof(wchar_t);
    wchar_t* buf = (wchar_t*)calloc(wideLen + 1, sizeof(wchar_t));
    if (!buf) { CloseHandle(h); return 1; }
    memcpy(buf, idWide, wideLen * sizeof(wchar_t));
    /* buf[wideLen] = 0 already from calloc — this is the second null */

    printf("  Buffer size: %zu bytes\n", bufBytes);
    printf("  Buffer hex (first 32 bytes): ");
    for (int i = 0; i < 32 && i < (int)bufBytes; i++) {
        printf("%02X ", ((unsigned char*)buf)[i]);
    }
    printf("\n");

    DWORD bytesReturned = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_SET_BLACKLIST,
                              buf, (DWORD)bufBytes,
                              NULL, 0, &bytesReturned, NULL);
    DWORD err = GetLastError();
    printf("  DeviceIoControl result: %s\n", ok ? "TRUE" : "FALSE");
    printf("  GetLastError: %lu\n", err);
    if (ok) {
        printf("  SUCCESS — device should now be hidden.\n");
    } else {
        printf("  FAILED — error %lu\n", err);
    }

    free(buf);
    CloseHandle(h);
    return ok ? 0 : 1;
}

static int cmd_status(void) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        printf("HidHide driver: NOT INSTALLED\n");
        printf("Run install_hidhide.bat to install it.\n");
        return 1;
    }
    printf("HidHide driver: INSTALLED and RUNNING\n");
    CloseHandle(h);
    return 0;
}

static int cmd_list(void) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed. Run install_hidhide.bat.\n");
        return 1;
    }
    int rc = cmd_list_blacklist(h);
    printf("\n");
    rc |= cmd_list_whitelist(h);
    CloseHandle(h);
    return rc;
}

/* Try to hide a device. If the IOCTL fails with the provided instance ID,
 * try resolving it via SetupAPI (the PnP manager may use a slightly
 * different format than what we derived from the HID path). */
static int cmd_hide(const char* instanceId) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }

    /* First attempt: use the ID as provided */
    wchar_t* existing = NULL;
    DWORD existingBytes = get_blacklist(h, &existing);
    wchar_t* newList = NULL;
    DWORD newBytes = build_appended_list(existing, existingBytes, instanceId, &newList);
    int rc = 1;
    if (newBytes > 0) {
        rc = set_blacklist(h, newList, newBytes);
    }
    free(newList);
    free(existing);

    /* If it failed, try resolving via SetupAPI */
    if (rc != 0) {
        fprintf(stderr, "Direct hide failed (error %lu). Trying SetupAPI resolution...\n", GetLastError());
        char resolvedId[1024] = {0};
        if (resolve_instance_id(instanceId, resolvedId, sizeof(resolvedId)) == 0) {
            /* Always retry with the resolved ID, even if it's case-insensitively
             * the same — the PnP manager uses UPPERCASE hex, and HidHide's
             * CM_Locate_DevNode validation requires exact case match. */
            if (strcmp(instanceId, resolvedId) != 0) {
                fprintf(stderr, "Resolved to: %s\n", resolvedId);
            }
            existing = NULL;
            existingBytes = get_blacklist(h, &existing);
            newList = NULL;
            newBytes = build_appended_list(existing, existingBytes, resolvedId, &newList);
            if (newBytes > 0) {
                rc = set_blacklist(h, newList, newBytes);
            }
            free(newList);
            free(existing);
            if (rc == 0) {
                printf("Hidden: %s\n", resolvedId);
                CloseHandle(h);
                return 0;
            }
        }
        fprintf(stderr, "Could not resolve device instance ID via SetupAPI.\n");
        fprintf(stderr, "Run 'configure_hidhide.exe list-devices' to see valid IDs.\n");
    } else {
        printf("Hidden: %s\n", instanceId);
    }

    CloseHandle(h);
    return rc;
}

static int cmd_unhide(const char* instanceId) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }
    wchar_t* existing = NULL;
    DWORD existingBytes = get_blacklist(h, &existing);
    wchar_t* newList = NULL;
    DWORD newBytes = build_removed_list(existing, existingBytes, instanceId, &newList);
    if (newBytes == (DWORD)-1) {
        printf("Device not in blacklist: %s\n", instanceId);
        free(existing);
        CloseHandle(h);
        return 0;
    }
    int rc = set_blacklist(h, newList, newBytes);
    free(newList);
    free(existing);
    if (rc == 0) printf("Unhidden: %s\n", instanceId);
    CloseHandle(h);
    return rc;
}

static int cmd_unhide_all(void) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }
    int rc = set_blacklist(h, NULL, 0);
    if (rc == 0) printf("All devices unhidden.\n");
    CloseHandle(h);
    return rc;
}

static int cmd_whitelist(const char* exePath) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }
    wchar_t* existing = NULL;
    DWORD existingBytes = get_whitelist(h, &existing);
    wchar_t* newList = NULL;
    DWORD newBytes = build_appended_list(existing, existingBytes, exePath, &newList);
    if (newBytes == 0) {
        fprintf(stderr, "Failed to build new whitelist.\n");
        free(existing);
        CloseHandle(h);
        return 1;
    }
    int rc = set_whitelist(h, newList, newBytes);
    free(newList);
    free(existing);
    if (rc == 0) printf("Whitelisted: %s\n", exePath);
    CloseHandle(h);
    return rc;
}

static int cmd_unwhitelist(const char* exePath) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }
    wchar_t* existing = NULL;
    DWORD existingBytes = get_whitelist(h, &existing);
    wchar_t* newList = NULL;
    DWORD newBytes = build_removed_list(existing, existingBytes, exePath, &newList);
    if (newBytes == (DWORD)-1) {
        printf("App not in whitelist: %s\n", exePath);
        free(existing);
        CloseHandle(h);
        return 0;
    }
    int rc = set_whitelist(h, newList, newBytes);
    free(newList);
    free(existing);
    if (rc == 0) printf("Unwhitelisted: %s\n", exePath);
    CloseHandle(h);
    return rc;
}

static int cmd_whitelist_clear(void) {
    HANDLE h = hidhide_open();
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "HidHide driver not installed.\n");
        return 1;
    }
    int rc = set_whitelist(h, NULL, 0);
    if (rc == 0) printf("Whitelist cleared.\n");
    CloseHandle(h);
    return rc;
}

static void print_help(void) {
    printf(
        "configure_hidhide — manage HidHide driver configuration\n"
        "\n"
        "Usage: configure_hidhide.exe <command> [args]\n"
        "\n"
        "Commands:\n"
        "  status                          Check if HidHide is installed/running\n"
        "  list                            List hidden devices + whitelisted apps\n"
        "  list-devices                    List all HID devices + their instance IDs\n"
        "  verify <instance-id>            Verify an ID with CM_Locate_DevNodeW (debug)\n"
        "  hide <instance-id>              Hide a device from all apps except whitelist\n"
        "  unhide <instance-id>            Unhide a device\n"
        "  unhide-all                      Unhide all devices\n"
        "  whitelist <exe-path>            Add an exe to the whitelist\n"
        "  unwhitelist <exe-path>          Remove an exe from the whitelist\n"
        "  whitelist-clear                 Remove all apps from whitelist\n"
        "  help                            Show this help\n"
        "\n"
        "Device Instance IDs look like: HID\\VID_045E&PID_028E\\7&1A2B3C4D&0&0000\n"
        "Get them from: TreadVR.exe --list (the 'HID:' line)\n"
        "\n"
        "Examples:\n"
        "  configure_hidhide.exe status\n"
        "  configure_hidhide.exe list\n"
        "  configure_hidhide.exe hide \"HID\\VID_046D&PID_C52B\\6&2C3B4D5E&0&0000\"\n"
        "  configure_hidhide.exe whitelist \"C:\\path\\to\\TreadVR.exe\"\n"
        "  configure_hidhide.exe unhide-all\n"
        "\n"
    );
}

int main(int argc, char** argv) {
    if (argc < 2) {
        print_help();
        return 1;
    }

    const char* cmd = argv[1];

    if (_stricmp(cmd, "help") == 0 || _stricmp(cmd, "--help") == 0 || _stricmp(cmd, "-h") == 0) {
        print_help();
        return 0;
    } else if (_stricmp(cmd, "status") == 0) {
        return cmd_status();
    } else if (_stricmp(cmd, "list") == 0) {
        return cmd_list();
    } else if (_stricmp(cmd, "list-devices") == 0) {
        return cmd_list_devices();
    } else if (_stricmp(cmd, "verify") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: verify <instance-id>\n"); return 1; }
        return cmd_verify(argv[2]);
    } else if (_stricmp(cmd, "hide") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: hide <instance-id>\n"); return 1; }
        return cmd_hide(argv[2]);
    } else if (_stricmp(cmd, "unhide") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: unhide <instance-id>\n"); return 1; }
        return cmd_unhide(argv[2]);
    } else if (_stricmp(cmd, "unhide-all") == 0) {
        return cmd_unhide_all();
    } else if (_stricmp(cmd, "whitelist") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: whitelist <exe-path>\n"); return 1; }
        return cmd_whitelist(argv[2]);
    } else if (_stricmp(cmd, "unwhitelist") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: unwhitelist <exe-path>\n"); return 1; }
        return cmd_unwhitelist(argv[2]);
    } else if (_stricmp(cmd, "whitelist-clear") == 0) {
        return cmd_whitelist_clear();
    }

    fprintf(stderr, "Unknown command: %s\n", cmd);
    print_help();
    return 1;
}
