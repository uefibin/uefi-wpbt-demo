/** @file
  OVMF DXE Driver that extracts a Windows Native Application PE binary from
  Firmware Volume (FV), stages it in EfiACPIReclaimMemory, and publishes an
  ACPI Windows Platform Binary Table (WPBT).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <IndustryStandard/Acpi.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

//
// Microsoft Windows Platform Binary Table (WPBT) definition (Revision 1)
//
#define EFI_ACPI_WPBT_REVISION             1
#define WPBT_CONTENT_LAYOUT_SINGLE_PE      1
#define WPBT_CONTENT_TYPE_NATIVE_APP       1

#define WPBT_DISABLE_VARIABLE_NAME         L"WpbtDisable"
#define WPBT_DEFAULT_CMDLINE_ARGS          L"--from-ovmf --url=https://github.com/uefibin/uefi-wpbt-demo/releases/latest/download/UefiDemoApp.exe"

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER  Header;
  UINT32                       HandoffSize;
  UINT64                       HandoffAddress;
  UINT8                        ContentLayout;
  UINT8                        ContentType;
  UINT16                       CommandLineArgumentsLength;
  //
  // Followed by CHAR16 CommandLineArguments[] (UTF-16LE, null-terminated)
  // when CommandLineArgumentsLength > 0.
  //
} EFI_ACPI_WPBT_TABLE;
#pragma pack()

/**
  Check whether WPBT publication has been disabled via UEFI Variable.

  To disable WPBT at runtime from UEFI Shell without reflashing firmware:
    setvar WpbtDisable -guid 50bea1e5-a2c5-46e9-9b3a-59596516b00a -nv -bs -rt =01

  @retval TRUE   WPBT is disabled by variable.
  @retval FALSE  WPBT is enabled (default).
**/
STATIC
BOOLEAN
IsWpbtDisabledByVariable (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT8       DisableFlag;
  UINTN       DataSize;

  DisableFlag = 0;
  DataSize    = sizeof (DisableFlag);

  Status = gRT->GetVariable (
                  WPBT_DISABLE_VARIABLE_NAME,
                  &gOvmfVariableGuid,
                  NULL,
                  &DataSize,
                  &DisableFlag
                  );
  if (!EFI_ERROR (Status) && (DisableFlag != 0)) {
    return TRUE;
  }

  return FALSE;
}

/**
  Entry point of OVMF WPBT DXE Driver.

  @param[in] ImageHandle    The firmware allocated handle for the EFI image.
  @param[in] SystemTable    A pointer to the EFI System Table.

  @retval EFI_SUCCESS       WPBT installed (or intentionally skipped).
  @retval Other             Error locating protocol, loading binary, or installing table.
**/
EFI_STATUS
EFIAPI
WpbtDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS               Status;
  EFI_ACPI_TABLE_PROTOCOL  *AcpiTableProtocol;
  VOID                     *FileBuffer;
  UINTN                    FileSize;
  EFI_PHYSICAL_ADDRESS     BinaryAddress;
  UINTN                    BinaryPages;
  UINTN                    CmdLineByteSize;
  UINTN                    TableSize;
  EFI_ACPI_WPBT_TABLE      *WpbtTable;
  UINTN                    TableKey;

  FileBuffer    = NULL;
  FileSize      = 0;
  BinaryAddress = 0;
  WpbtTable     = NULL;

  //
  // 1. Check runtime kill-switch variable
  //
  if (IsWpbtDisabledByVariable ()) {
    DEBUG ((DEBUG_INFO, "[WpbtDxe] Disabled via UEFI Variable '%s', skipping WPBT.\n", WPBT_DISABLE_VARIABLE_NAME));
    return EFI_SUCCESS;
  }

  //
  // 2. Locate EFI_ACPI_TABLE_PROTOCOL
  //
  Status = gBS->LocateProtocol (
                  &gEfiAcpiTableProtocolGuid,
                  NULL,
                  (VOID **)&AcpiTableProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] Failed to locate EFI_ACPI_TABLE_PROTOCOL: %r\n", Status));
    return Status;
  }

  //
  // 3. Extract the embedded Windows Native PE binary from FV (RAW section)
  //
  Status = GetSectionFromAnyFv (
             &gOvmfWpbtBinaryFileGuid,
             EFI_SECTION_RAW,
             0,
             &FileBuffer,
             &FileSize
             );
  if (EFI_ERROR (Status) || (FileBuffer == NULL) || (FileSize < 2)) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] Failed to load WPBT binary from FV: %r\n", Status));
    return EFI_NOT_FOUND;
  }

  if (FileSize > MAX_UINT32) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] WPBT binary too large: 0x%lx\n", (UINT64)FileSize));
    FreePool (FileBuffer);
    return EFI_BAD_BUFFER_SIZE;
  }

  //
  // Basic PE sanity check ("MZ" DOS signature)
  //
  if ((((UINT8 *)FileBuffer)[0] != 'M') || (((UINT8 *)FileBuffer)[1] != 'Z')) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] Embedded binary does not have a valid MZ signature.\n"));
    FreePool (FileBuffer);
    return EFI_UNSUPPORTED;
  }

  //
  // 4. Allocate EfiACPIReclaimMemory per Microsoft WPBT specification
  //
  BinaryPages = EFI_SIZE_TO_PAGES (FileSize);
  Status      = gBS->AllocatePages (
                       AllocateAnyPages,
                       EfiACPIReclaimMemory,
                       BinaryPages,
                       &BinaryAddress
                       );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] AllocatePages(EfiACPIReclaimMemory) failed: %r\n", Status));
    FreePool (FileBuffer);
    return Status;
  }

  ZeroMem ((VOID *)(UINTN)BinaryAddress, EFI_PAGES_TO_SIZE (BinaryPages));
  CopyMem ((VOID *)(UINTN)BinaryAddress, FileBuffer, FileSize);
  FreePool (FileBuffer);
  FileBuffer = NULL;

  //
  // 5. Build WPBT ACPI table with UTF-16LE command-line arguments
  //
  CmdLineByteSize = sizeof (WPBT_DEFAULT_CMDLINE_ARGS);
  TableSize       = sizeof (EFI_ACPI_WPBT_TABLE) + CmdLineByteSize;
  WpbtTable       = AllocateZeroPool (TableSize);
  if (WpbtTable == NULL) {
    gBS->FreePages (BinaryAddress, BinaryPages);
    return EFI_OUT_OF_RESOURCES;
  }

  WpbtTable->Header.Signature       = EFI_ACPI_6_5_PLATFORM_BINARY_TABLE_SIGNATURE;
  WpbtTable->Header.Length          = (UINT32)TableSize;
  WpbtTable->Header.Revision        = EFI_ACPI_WPBT_REVISION;
  CopyMem (WpbtTable->Header.OemId, "OVMF  ", 6);
  WpbtTable->Header.OemTableId      = SIGNATURE_64 ('W', 'P', 'B', 'T', 'D', 'E', 'M', 'O');
  WpbtTable->Header.OemRevision     = 1;
  WpbtTable->Header.CreatorId       = SIGNATURE_32 ('E', 'D', 'K', '2');
  WpbtTable->Header.CreatorRevision = 1;

  WpbtTable->HandoffSize                = (UINT32)FileSize;
  WpbtTable->HandoffAddress             = (UINT64)BinaryAddress;
  WpbtTable->ContentLayout              = WPBT_CONTENT_LAYOUT_SINGLE_PE;
  WpbtTable->ContentType                = WPBT_CONTENT_TYPE_NATIVE_APP;
  WpbtTable->CommandLineArgumentsLength = (UINT16)CmdLineByteSize;

  CopyMem (
    (UINT8 *)WpbtTable + sizeof (EFI_ACPI_WPBT_TABLE),
    WPBT_DEFAULT_CMDLINE_ARGS,
    CmdLineByteSize
    );

  //
  // 6. Publish WPBT via EFI_ACPI_TABLE_PROTOCOL (Checksum is computed automatically)
  //
  TableKey = 0;
  Status   = AcpiTableProtocol->InstallAcpiTable (
                                  AcpiTableProtocol,
                                  WpbtTable,
                                  TableSize,
                                  &TableKey
                                  );
  FreePool (WpbtTable);

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[WpbtDxe] InstallAcpiTable(WPBT) failed: %r\n", Status));
    gBS->FreePages (BinaryAddress, BinaryPages);
    return Status;
  }

  DEBUG ((
    DEBUG_INFO,
    "[WpbtDxe] WPBT installed: HandoffAddr=0x%lx, Size=%u bytes, TableLen=%u, Key=%u\n",
    (UINT64)BinaryAddress,
    (UINT32)FileSize,
    (UINT32)TableSize,
    (UINT32)TableKey
    ));

  return EFI_SUCCESS;
}
