/* The part of the UEFI specification (2.x, x64) the game's UEFI port uses:
 * the system table, boot and runtime services, and the protocols for the
 * screen (GOP), keyboard (simple text input ex), mouse (simple and absolute
 * pointer), files (simple file system) and the loaded image.
 *
 * Written from the specification rather than taken from EDK2 or gnu-efi, so
 * the port has no third-party code to account for. Only what is called is
 * typed; every other slot in a table is a void* of the right width, because
 * the ORDER is what matters -- a missing slot moves every later one.
 *
 * Every function the firmware provides uses the Microsoft x64 calling
 * convention (EFIAPI), whatever the compiler's default is. */
#ifndef OD_UEFI_EFI_H
#define OD_UEFI_EFI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EFIAPI __attribute__((ms_abi))

typedef uint64_t UINTN;
typedef UINTN    EFI_STATUS;
typedef void*    EFI_HANDLE;
typedef void*    EFI_EVENT;
typedef uint16_t CHAR16;
typedef uint64_t EFI_PHYSICAL_ADDRESS;

#define EFI_ERR(n)            (0x8000000000000000ULL | (n))
#define EFI_SUCCESS           0
#define EFI_INVALID_PARAMETER EFI_ERR(2)
#define EFI_UNSUPPORTED       EFI_ERR(3)
#define EFI_BUFFER_TOO_SMALL  EFI_ERR(5)
#define EFI_NOT_READY         EFI_ERR(6)
#define EFI_DEVICE_ERROR      EFI_ERR(7)
#define EFI_WRITE_PROTECTED   EFI_ERR(8)
#define EFI_OUT_OF_RESOURCES  EFI_ERR(9)
#define EFI_VOLUME_FULL       EFI_ERR(11)
#define EFI_NOT_FOUND         EFI_ERR(14)
#define EFI_ACCESS_DENIED     EFI_ERR(15)
#define EFI_ERROR(s)          (((EFI_STATUS)(s)) >> 63)

typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } EFI_GUID;

typedef struct {
    uint64_t Signature;
    uint32_t Revision, HeaderSize, CRC32, Reserved;
} EFI_TABLE_HEADER;

typedef struct {
    uint16_t Year;
    uint8_t  Month, Day, Hour, Minute, Second, Pad1;
    uint32_t Nanosecond;
    int16_t  TimeZone;
    uint8_t  Daylight, Pad2;
} EFI_TIME;

/* ── console ── */
typedef struct { uint16_t ScanCode; CHAR16 UnicodeChar; } EFI_INPUT_KEY;

typedef struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, uint8_t);
    EFI_STATUS (EFIAPI *ReadKeyStroke)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL*, EFI_INPUT_KEY*);
    EFI_EVENT WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, uint8_t);
    EFI_STATUS (EFIAPI *OutputString)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, const CHAR16*);
    void* TestString;
    void* QueryMode;
    void* SetMode;
    void* SetAttribute;
    EFI_STATUS (EFIAPI *ClearScreen)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*);
    void* SetCursorPosition;
    EFI_STATUS (EFIAPI *EnableCursor)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*, uint8_t);
    void* Mode;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

/* Shift state, valid when bit 31 (EFI_SHIFT_STATE_VALID) is set. */
#define EFI_SHIFT_STATE_VALID     0x80000000u
#define EFI_RIGHT_SHIFT_PRESSED   0x00000001u
#define EFI_LEFT_SHIFT_PRESSED    0x00000002u
#define EFI_RIGHT_CONTROL_PRESSED 0x00000004u
#define EFI_LEFT_CONTROL_PRESSED  0x00000008u
#define EFI_RIGHT_ALT_PRESSED     0x00000010u
#define EFI_LEFT_ALT_PRESSED      0x00000020u

typedef struct { uint32_t KeyShiftState; uint8_t KeyToggleState; } EFI_KEY_STATE;
typedef struct { EFI_INPUT_KEY Key; EFI_KEY_STATE KeyState; } EFI_KEY_DATA;

typedef struct EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL*, uint8_t);
    EFI_STATUS (EFIAPI *ReadKeyStrokeEx)(struct EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL*, EFI_KEY_DATA*);
    EFI_EVENT WaitForKeyEx;
    void* SetState;
    void* RegisterKeyNotify;
    void* UnregisterKeyNotify;
} EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL;

/* ── boot and runtime services ── */
typedef enum { AllocateAnyPages, AllocateMaxAddress, AllocateAddress } EFI_ALLOCATE_TYPE;
#define EfiLoaderData 2

typedef struct {
    uint32_t Type, Pad;
    EFI_PHYSICAL_ADDRESS PhysicalStart;
    uint64_t VirtualStart, NumberOfPages, Attribute;
} EFI_MEMORY_DESCRIPTOR;
#define EfiConventionalMemory 7

typedef struct {
    EFI_TABLE_HEADER Hdr;
    UINTN (EFIAPI *RaiseTPL)(UINTN);
    void (EFIAPI *RestoreTPL)(UINTN);
    EFI_STATUS (EFIAPI *AllocatePages)(EFI_ALLOCATE_TYPE, uint32_t, UINTN, EFI_PHYSICAL_ADDRESS*);
    EFI_STATUS (EFIAPI *FreePages)(EFI_PHYSICAL_ADDRESS, UINTN);
    EFI_STATUS (EFIAPI *GetMemoryMap)(UINTN*, EFI_MEMORY_DESCRIPTOR*, UINTN*, UINTN*, uint32_t*);
    EFI_STATUS (EFIAPI *AllocatePool)(uint32_t, UINTN, void**);
    EFI_STATUS (EFIAPI *FreePool)(void*);
    void* CreateEvent;
    void* SetTimer;
    EFI_STATUS (EFIAPI *WaitForEvent)(UINTN, EFI_EVENT*, UINTN*);
    void* SignalEvent;
    void* CloseEvent;
    EFI_STATUS (EFIAPI *CheckEvent)(EFI_EVENT);
    void* InstallProtocolInterface;
    void* ReinstallProtocolInterface;
    void* UninstallProtocolInterface;
    EFI_STATUS (EFIAPI *HandleProtocol)(EFI_HANDLE, const EFI_GUID*, void**);
    void* Reserved;
    void* RegisterProtocolNotify;
    void* LocateHandle;
    void* LocateDevicePath;
    void* InstallConfigurationTable;
    void* LoadImage;
    void* StartImage;
    EFI_STATUS (EFIAPI *Exit)(EFI_HANDLE, EFI_STATUS, UINTN, CHAR16*);
    void* UnloadImage;
    void* ExitBootServices;
    void* GetNextMonotonicCount;
    EFI_STATUS (EFIAPI *Stall)(UINTN);
    EFI_STATUS (EFIAPI *SetWatchdogTimer)(UINTN, uint64_t, UINTN, CHAR16*);
    EFI_STATUS (EFIAPI *ConnectController)(EFI_HANDLE, EFI_HANDLE*, void* remainingPath, uint8_t recursive);
    void* DisconnectController;
    void* OpenProtocol;
    void* CloseProtocol;
    void* OpenProtocolInformation;
    void* ProtocolsPerHandle;
    EFI_STATUS (EFIAPI *LocateHandleBuffer)(uint32_t, const EFI_GUID*, void*, UINTN*, EFI_HANDLE**);
    EFI_STATUS (EFIAPI *LocateProtocol)(const EFI_GUID*, void*, void**);
    void* InstallMultipleProtocolInterfaces;
    void* UninstallMultipleProtocolInterfaces;
    void* CalculateCrc32;
    void* CopyMem;
    void* SetMem;
    void* CreateEventEx;
} EFI_BOOT_SERVICES;
#define AllHandles 0
#define ByProtocol 2
#define TPL_NOTIFY 16

typedef enum { EfiResetCold, EfiResetWarm, EfiResetShutdown } EFI_RESET_TYPE;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    EFI_STATUS (EFIAPI *GetTime)(EFI_TIME*, void*);
    void* SetTime;
    void* GetWakeupTime;
    void* SetWakeupTime;
    void* SetVirtualAddressMap;
    void* ConvertPointer;
    void* GetVariable;
    void* GetNextVariableName;
    void* SetVariable;
    void* GetNextHighMonotonicCount;
    void (EFIAPI *ResetSystem)(EFI_RESET_TYPE, EFI_STATUS, UINTN, void*);
} EFI_RUNTIME_SERVICES;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16* FirmwareVendor;
    uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL* ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* StdErr;
    EFI_RUNTIME_SERVICES* RuntimeServices;
    EFI_BOOT_SERVICES* BootServices;
    UINTN NumberOfTableEntries;
    void* ConfigurationTable;
} EFI_SYSTEM_TABLE;

/* ── the loaded image and where it came from ── */
typedef struct { uint8_t Type, SubType; uint8_t Length[2]; } EFI_DEVICE_PATH;
#define MEDIA_DEVICE_PATH   4
#define MEDIA_FILEPATH_DP   4
#define END_DEVICE_PATH     0x7f

typedef struct {
    uint32_t Revision;
    EFI_HANDLE ParentHandle;
    EFI_SYSTEM_TABLE* SystemTable;
    EFI_HANDLE DeviceHandle;
    EFI_DEVICE_PATH* FilePath;
    void* Reserved;
    uint32_t LoadOptionsSize;
    void* LoadOptions;
    void* ImageBase;
    uint64_t ImageSize;
    uint32_t ImageCodeType, ImageDataType;
    void* Unload;
} EFI_LOADED_IMAGE_PROTOCOL;

/* ── files ── */
#define EFI_FILE_MODE_READ   0x0000000000000001ULL
#define EFI_FILE_MODE_WRITE  0x0000000000000002ULL
#define EFI_FILE_MODE_CREATE 0x8000000000000000ULL
#define EFI_FILE_READ_ONLY   0x01ULL
#define EFI_FILE_DIRECTORY   0x10ULL

typedef struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (EFIAPI *Open)(struct EFI_FILE_PROTOCOL*, struct EFI_FILE_PROTOCOL**, const CHAR16*, uint64_t, uint64_t);
    EFI_STATUS (EFIAPI *Close)(struct EFI_FILE_PROTOCOL*);
    EFI_STATUS (EFIAPI *Delete)(struct EFI_FILE_PROTOCOL*);
    EFI_STATUS (EFIAPI *Read)(struct EFI_FILE_PROTOCOL*, UINTN*, void*);
    EFI_STATUS (EFIAPI *Write)(struct EFI_FILE_PROTOCOL*, UINTN*, const void*);
    EFI_STATUS (EFIAPI *GetPosition)(struct EFI_FILE_PROTOCOL*, uint64_t*);
    EFI_STATUS (EFIAPI *SetPosition)(struct EFI_FILE_PROTOCOL*, uint64_t);
    EFI_STATUS (EFIAPI *GetInfo)(struct EFI_FILE_PROTOCOL*, const EFI_GUID*, UINTN*, void*);
    EFI_STATUS (EFIAPI *SetInfo)(struct EFI_FILE_PROTOCOL*, const EFI_GUID*, UINTN, const void*);
    EFI_STATUS (EFIAPI *Flush)(struct EFI_FILE_PROTOCOL*);
} EFI_FILE_PROTOCOL;

typedef struct {
    uint64_t Size, FileSize, PhysicalSize;
    EFI_TIME CreateTime, LastAccessTime, ModificationTime;
    uint64_t Attribute;
    CHAR16 FileName[1];   /* NUL-terminated, Size covers it */
} EFI_FILE_INFO;

typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL*, EFI_FILE_PROTOCOL**);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

/* ── the screen ── */
typedef enum {
    PixelRedGreenBlueReserved8BitPerColor,
    PixelBlueGreenRedReserved8BitPerColor,
    PixelBitMask,
    PixelBltOnly
} EFI_GRAPHICS_PIXEL_FORMAT;

typedef struct { uint32_t RedMask, GreenMask, BlueMask, ReservedMask; } EFI_PIXEL_BITMASK;

typedef struct {
    uint32_t Version, HorizontalResolution, VerticalResolution;
    EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
    EFI_PIXEL_BITMASK PixelInformation;
    uint32_t PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t MaxMode, Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINTN SizeOfInfo;
    EFI_PHYSICAL_ADDRESS FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct { uint8_t Blue, Green, Red, Reserved; } EFI_GRAPHICS_OUTPUT_BLT_PIXEL;
typedef enum { EfiBltVideoFill, EfiBltVideoToBltBuffer, EfiBltBufferToVideo, EfiBltVideoToVideo } EFI_GRAPHICS_OUTPUT_BLT_OPERATION;

typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *QueryMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL*, uint32_t, UINTN*, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION**);
    EFI_STATUS (EFIAPI *SetMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL*, uint32_t);
    EFI_STATUS (EFIAPI *Blt)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL*, EFI_GRAPHICS_OUTPUT_BLT_PIXEL*,
                             EFI_GRAPHICS_OUTPUT_BLT_OPERATION, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN);
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE* Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

/* ── pointers ── */
typedef struct { uint64_t ResolutionX, ResolutionY, ResolutionZ; uint8_t LeftButton, RightButton; } EFI_SIMPLE_POINTER_MODE;
typedef struct { int32_t RelativeMovementX, RelativeMovementY, RelativeMovementZ; uint8_t LeftButton, RightButton; } EFI_SIMPLE_POINTER_STATE;
typedef struct EFI_SIMPLE_POINTER_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_POINTER_PROTOCOL*, uint8_t);
    EFI_STATUS (EFIAPI *GetState)(struct EFI_SIMPLE_POINTER_PROTOCOL*, EFI_SIMPLE_POINTER_STATE*);
    EFI_EVENT WaitForInput;
    EFI_SIMPLE_POINTER_MODE* Mode;
} EFI_SIMPLE_POINTER_PROTOCOL;

typedef struct { uint64_t AbsoluteMinX, AbsoluteMinY, AbsoluteMinZ, AbsoluteMaxX, AbsoluteMaxY, AbsoluteMaxZ; uint32_t Attributes; } EFI_ABSOLUTE_POINTER_MODE;
typedef struct { uint64_t CurrentX, CurrentY, CurrentZ; uint32_t ActiveButtons; } EFI_ABSOLUTE_POINTER_STATE;
typedef struct EFI_ABSOLUTE_POINTER_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_ABSOLUTE_POINTER_PROTOCOL*, uint8_t);
    EFI_STATUS (EFIAPI *GetState)(struct EFI_ABSOLUTE_POINTER_PROTOCOL*, EFI_ABSOLUTE_POINTER_STATE*);
    EFI_EVENT WaitForInput;
    EFI_ABSOLUTE_POINTER_MODE* Mode;
} EFI_ABSOLUTE_POINTER_PROTOCOL;

/* ── USB I/O: what a USB device's interface offers anyone, driver or not ── */
typedef struct { uint8_t RequestType, Request; uint16_t Value, Index, Length; } EFI_USB_DEVICE_REQUEST;
typedef enum { EfiUsbDataIn, EfiUsbDataOut, EfiUsbNoData } EFI_USB_DATA_DIRECTION;
typedef struct __attribute__((packed)) {
    uint8_t Length, DescriptorType, InterfaceNumber, AlternateSetting, NumEndpoints;
    uint8_t InterfaceClass, InterfaceSubClass, InterfaceProtocol, Interface;
} EFI_USB_INTERFACE_DESCRIPTOR;
typedef struct __attribute__((packed)) {
    uint8_t Length, DescriptorType, EndpointAddress, Attributes;
    uint16_t MaxPacketSize;
    uint8_t Interval;
} EFI_USB_ENDPOINT_DESCRIPTOR;
typedef EFI_STATUS (EFIAPI *EFI_ASYNC_USB_TRANSFER_CALLBACK)(void* data, UINTN length, void* context, uint32_t status);
typedef struct EFI_USB_IO_PROTOCOL {
    EFI_STATUS (EFIAPI *UsbControlTransfer)(struct EFI_USB_IO_PROTOCOL*, EFI_USB_DEVICE_REQUEST*, EFI_USB_DATA_DIRECTION,
                                            uint32_t timeoutMs, void* data, UINTN length, uint32_t* status);
    void* UsbBulkTransfer;
    EFI_STATUS (EFIAPI *UsbAsyncInterruptTransfer)(struct EFI_USB_IO_PROTOCOL*, uint8_t endpoint, uint8_t isNew,
                                                   UINTN intervalMs, UINTN length, EFI_ASYNC_USB_TRANSFER_CALLBACK, void* context);
    void* UsbSyncInterruptTransfer;
    void* UsbIsochronousTransfer;
    void* UsbAsyncIsochronousTransfer;
    void* UsbGetDeviceDescriptor;
    void* UsbGetConfigDescriptor;
    EFI_STATUS (EFIAPI *UsbGetInterfaceDescriptor)(struct EFI_USB_IO_PROTOCOL*, EFI_USB_INTERFACE_DESCRIPTOR*);
    EFI_STATUS (EFIAPI *UsbGetEndpointDescriptor)(struct EFI_USB_IO_PROTOCOL*, uint8_t index, EFI_USB_ENDPOINT_DESCRIPTOR*);
    void* UsbGetStringDescriptor;
    void* UsbGetSupportedLanguages;
    void* UsbPortReset;
} EFI_USB_IO_PROTOCOL;

/* ── GUIDs ── */
#define OD_EFI_GUID(a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) \
    { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }
static const EFI_GUID EFI_LOADED_IMAGE_PROTOCOL_GUID =
    OD_EFI_GUID(0x5B1B31A1, 0x9562, 0x11d2, 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B);
static const EFI_GUID EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID =
    OD_EFI_GUID(0x964e5b22, 0x6459, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
static const EFI_GUID EFI_FILE_INFO_GUID =
    OD_EFI_GUID(0x09576e92, 0x6d3f, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
static const EFI_GUID EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID =
    OD_EFI_GUID(0x9042a9de, 0x23dc, 0x4a38, 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a);
static const EFI_GUID EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL_GUID =
    OD_EFI_GUID(0xdd9e7534, 0x7762, 0x4698, 0x8c, 0x14, 0xf5, 0x85, 0x17, 0xa6, 0x25, 0xaa);
static const EFI_GUID EFI_SIMPLE_POINTER_PROTOCOL_GUID =
    OD_EFI_GUID(0x31878c87, 0x0b75, 0x11d5, 0x9a, 0x4f, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d);
static const EFI_GUID EFI_DEVICE_PATH_PROTOCOL_GUID =
    OD_EFI_GUID(0x09576e91, 0x6d3f, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
static const EFI_GUID EFI_USB_IO_PROTOCOL_GUID =
    OD_EFI_GUID(0x2B2F68D6, 0x0CD2, 0x44cf, 0x8E, 0x8B, 0xBB, 0xA2, 0x0B, 0x1B, 0x5B, 0x75);
static const EFI_GUID EFI_ABSOLUTE_POINTER_PROTOCOL_GUID =
    OD_EFI_GUID(0x8D59D32B, 0xC655, 0x4AE9, 0x9B, 0x15, 0xF2, 0x59, 0x04, 0x99, 0x2A, 0x43);

/* Set by the entry point (src/platform/uefi/entry.c) before anything else runs. */
extern EFI_HANDLE        od_efi_image;
extern EFI_SYSTEM_TABLE* od_efi_st;
extern EFI_BOOT_SERVICES* od_efi_bs;

#ifdef __cplusplus
}
#endif

#endif
