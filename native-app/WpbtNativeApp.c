/** @file
  Windows Native Application (IMAGE_SUBSYSTEM_NATIVE) Stage 1 Dropper for ACPI WPBT.

  Executed by Windows Session Manager (smss.exe) during early boot before
  the Win32 subsystem (csrss.exe / kernel32.dll) or TCP/IP network are available.
  Links strictly against ntdll.lib with zero CRT dependencies.

  Actions on boot:
    1. Parse --url=<target> from WPBT command-line arguments (or use default GitHub URL).
    2. Create C:\ProgramData\WpbtDemo and write embedded Stage 2 WpbtLauncher.exe.
    3. Register HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run\UefiWpbtDemoLauncher
       so WpbtLauncher.exe runs on desktop login to download and launch the UI demo app.
    4. Record telemetry under HKLM\SOFTWARE\WpbtDemo and append C:\wpbt_log.txt.
    5. Terminate cleanly via NtTerminateProcess so smss.exe resumes boot.
**/

#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winternl.h>

#include "EmbeddedLauncher.h"

#ifndef NtCurrentProcess
#define NtCurrentProcess()  ((HANDLE)(LONG_PTR)-1)
#endif

#ifndef FILE_DIRECTORY_FILE
#define FILE_DIRECTORY_FILE             0x00000001
#endif

#ifndef FILE_OPEN_IF
#define FILE_OPEN_IF                    0x00000003
#endif

#ifndef FILE_OVERWRITE_IF
#define FILE_OVERWRITE_IF               0x00000005
#endif

#ifndef FILE_SYNCHRONOUS_IO_NONALERT
#define FILE_SYNCHRONOUS_IO_NONALERT    0x00000020
#endif

#ifndef FILE_NON_DIRECTORY_FILE
#define FILE_NON_DIRECTORY_FILE         0x00000040
#endif

#ifndef FILE_WRITE_TO_END_OF_FILE
#define FILE_WRITE_TO_END_OF_FILE       0xFFFFFFFF
#endif

#ifndef REG_OPTION_NON_VOLATILE
#define REG_OPTION_NON_VOLATILE         0x00000000L
#endif

static const WCHAR g_DefaultDownloadUrl[] =
  L"https://github.com/uefibin/uefi-wpbt-demo/releases/latest/download/UefiDemoApp.exe";

typedef struct _TIME_FIELDS {
  SHORT Year;
  SHORT Month;
  SHORT Day;
  SHORT Hour;
  SHORT Minute;
  SHORT Second;
  SHORT Milliseconds;
  SHORT Weekday;
} TIME_FIELDS, *PTIME_FIELDS;

typedef enum _KEY_VALUE_INFORMATION_CLASS {
  KeyValueBasicInformation = 0,
  KeyValueFullInformation,
  KeyValuePartialInformation
} KEY_VALUE_INFORMATION_CLASS;

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
  ULONG TitleIndex;
  ULONG Type;
  ULONG DataLength;
  UCHAR Data[1];
} KEY_VALUE_PARTIAL_INFORMATION, *PKEY_VALUE_PARTIAL_INFORMATION;

//
// Native NT APIs imported directly from ntdll.dll
//
NTSYSAPI
NTSTATUS
NTAPI
NtDisplayString (
  IN PUNICODE_STRING String
  );

NTSYSAPI
VOID
NTAPI
RtlTimeToTimeFields (
  IN  PLARGE_INTEGER Time,
  OUT PTIME_FIELDS   TimeFields
  );

NTSYSAPI
NTSTATUS
NTAPI
NtWriteFile (
  IN     HANDLE           FileHandle,
  IN     HANDLE           Event OPTIONAL,
  IN     PIO_APC_ROUTINE  ApcRoutine OPTIONAL,
  IN     PVOID            ApcContext OPTIONAL,
  OUT    PIO_STATUS_BLOCK IoStatusBlock,
  IN     PVOID            Buffer,
  IN     ULONG            Length,
  IN     PLARGE_INTEGER   ByteOffset OPTIONAL,
  IN     PULONG           Key OPTIONAL
  );

NTSYSAPI
NTSTATUS
NTAPI
NtCreateKey (
  OUT    PHANDLE            KeyHandle,
  IN     ACCESS_MASK        DesiredAccess,
  IN     POBJECT_ATTRIBUTES ObjectAttributes,
  IN     ULONG              TitleIndex,
  IN     PUNICODE_STRING    Class OPTIONAL,
  IN     ULONG              CreateOptions,
  OUT    PULONG             Disposition OPTIONAL
  );

NTSYSAPI
NTSTATUS
NTAPI
NtQueryValueKey (
  IN     HANDLE                      KeyHandle,
  IN     PUNICODE_STRING             ValueName,
  IN     KEY_VALUE_INFORMATION_CLASS KeyValueInformationClass,
  OUT    PVOID                       KeyValueInformation OPTIONAL,
  IN     ULONG                       Length,
  OUT    PULONG                      ResultLength
  );

NTSYSAPI
NTSTATUS
NTAPI
NtSetValueKey (
  IN     HANDLE          KeyHandle,
  IN     PUNICODE_STRING ValueName,
  IN     ULONG           TitleIndex OPTIONAL,
  IN     ULONG           Type,
  IN     PVOID           Data OPTIONAL,
  IN     ULONG           DataSize
  );

NTSYSAPI
NTSTATUS
NTAPI
NtTerminateProcess (
  IN     HANDLE   ProcessHandle OPTIONAL,
  IN     NTSTATUS ExitStatus
  );

//
// Minimal no-CRT helpers
//
typedef struct _ASCII_BUF {
  CHAR  Data[2048];
  ULONG Len;
} ASCII_BUF;

static VOID
BufAppendChar (
  IN OUT ASCII_BUF *Buf,
  IN     CHAR       Ch
  )
{
  if (Buf->Len + 1 < sizeof (Buf->Data)) {
    Buf->Data[Buf->Len++] = Ch;
    Buf->Data[Buf->Len]   = '\0';
  }
}

static VOID
BufAppendStr (
  IN OUT ASCII_BUF  *Buf,
  IN     const CHAR *Str
  )
{
  if (Str == NULL) {
    return;
  }
  while (*Str != '\0') {
    BufAppendChar (Buf, *Str++);
  }
}

static VOID
BufAppendUnicodeAsAscii (
  IN OUT ASCII_BUF             *Buf,
  IN     const UNICODE_STRING  *Uni
  )
{
  ULONG Count;
  ULONG Index;

  if ((Uni == NULL) || (Uni->Buffer == NULL) || (Uni->Length == 0)) {
    BufAppendStr (Buf, "<empty>");
    return;
  }

  Count = Uni->Length / sizeof (WCHAR);
  for (Index = 0; Index < Count; Index++) {
    WCHAR Wc = Uni->Buffer[Index];
    if (Wc == L'\0') {
      break;
    }
    BufAppendChar (Buf, (Wc >= 0x20 && Wc <= 0x7E) ? (CHAR)Wc : '?');
  }
}

static VOID
BufAppendUIntDec (
  IN OUT ASCII_BUF *Buf,
  IN     ULONG      Value,
  IN     ULONG      MinWidth
  )
{
  CHAR  Tmp[16];
  ULONG Pos = 0;

  if (Value == 0) {
    Tmp[Pos++] = '0';
  } else {
    while (Value > 0 && Pos < sizeof (Tmp)) {
      Tmp[Pos++] = (CHAR)('0' + (Value % 10));
      Value /= 10;
    }
  }

  while (Pos < MinWidth && Pos < sizeof (Tmp)) {
    Tmp[Pos++] = '0';
  }

  while (Pos > 0) {
    BufAppendChar (Buf, Tmp[--Pos]);
  }
}

static VOID
BufAppendHex32 (
  IN OUT ASCII_BUF *Buf,
  IN     ULONG      Value
  )
{
  static const CHAR HexDigits[] = "0123456789ABCDEF";
  INT Shift;

  BufAppendStr (Buf, "0x");
  for (Shift = 28; Shift >= 0; Shift -= 4) {
    BufAppendChar (Buf, HexDigits[(Value >> Shift) & 0xF]);
  }
}

static ULONG
WideStrLen (
  IN const WCHAR *Str
  )
{
  ULONG Len = 0;
  if (Str == NULL) {
    return 0;
  }
  while (Str[Len] != L'\0') {
    Len++;
  }
  return Len;
}

static VOID
WideCopy (
  OUT WCHAR       *Dst,
  IN  ULONG        DstChars,
  IN  const WCHAR *Src
  )
{
  ULONG i = 0;
  if ((Dst == NULL) || (DstChars == 0)) {
    return;
  }
  if (Src != NULL) {
    while ((i + 1 < DstChars) && (Src[i] != L'\0')) {
      Dst[i] = Src[i];
      i++;
    }
  }
  Dst[i] = L'\0';
}

static VOID
WideAppend (
  IN OUT WCHAR       *Dst,
  IN     ULONG        DstChars,
  IN     const WCHAR *Src
  )
{
  ULONG Cur = WideStrLen (Dst);
  ULONG i = 0;
  if ((Dst == NULL) || (Src == NULL) || (Cur >= DstChars)) {
    return;
  }
  while ((Cur + 1 < DstChars) && (Src[i] != L'\0')) {
    Dst[Cur++] = Src[i++];
  }
  Dst[Cur] = L'\0';
}

static WCHAR
AsciiLowerW (
  IN WCHAR Ch
  )
{
  if ((Ch >= L'A') && (Ch <= L'Z')) {
    return (WCHAR)(Ch + (L'a' - L'A'));
  }
  return Ch;
}

static VOID
ExtractDownloadUrl (
  IN  const UNICODE_STRING *CmdLine,
  OUT WCHAR                *OutUrl,
  IN  ULONG                 OutUrlChars
  )
{
  static const WCHAR Prefix[] = L"--url=";
  const ULONG PrefixLen = 6;
  ULONG Count;
  ULONG i;

  WideCopy (OutUrl, OutUrlChars, g_DefaultDownloadUrl);
  if ((CmdLine == NULL) || (CmdLine->Buffer == NULL) || (CmdLine->Length == 0)) {
    return;
  }

  Count = CmdLine->Length / sizeof (WCHAR);
  for (i = 0; i + PrefixLen < Count; i++) {
    ULONG j;
    BOOLEAN Match = TRUE;
    if ((i > 0) && (CmdLine->Buffer[i - 1] != L' ') && (CmdLine->Buffer[i - 1] != L'\t')) {
      continue;
    }
    for (j = 0; j < PrefixLen; j++) {
      if (AsciiLowerW (CmdLine->Buffer[i + j]) != Prefix[j]) {
        Match = FALSE;
        break;
      }
    }
    if (Match) {
      ULONG Start = i + PrefixLen;
      ULONG OutIdx = 0;
      BOOLEAN Quoted = FALSE;

      if ((Start < Count) && (CmdLine->Buffer[Start] == L'"')) {
        Quoted = TRUE;
        Start++;
      }

      while ((Start < Count) && (OutIdx + 1 < OutUrlChars)) {
        WCHAR C = CmdLine->Buffer[Start++];
        if (C == L'\0') {
          break;
        }
        if (Quoted) {
          if (C == L'"') {
            break;
          }
        } else {
          if ((C == L' ') || (C == L'\t') || (C == L'"')) {
            break;
          }
        }
        OutUrl[OutIdx++] = C;
      }
      if (OutIdx > 0) {
        OutUrl[OutIdx] = L'\0';
      }
      return;
    }
  }
}

static VOID
FormatUtcWide (
  IN  const TIME_FIELDS *Tf,
  OUT WCHAR             *OutBuf
  )
{
  OutBuf[0]  = (WCHAR)(L'0' + (Tf->Year / 1000) % 10);
  OutBuf[1]  = (WCHAR)(L'0' + (Tf->Year / 100) % 10);
  OutBuf[2]  = (WCHAR)(L'0' + (Tf->Year / 10) % 10);
  OutBuf[3]  = (WCHAR)(L'0' + Tf->Year % 10);
  OutBuf[4]  = L'-';
  OutBuf[5]  = (WCHAR)(L'0' + (Tf->Month / 10) % 10);
  OutBuf[6]  = (WCHAR)(L'0' + Tf->Month % 10);
  OutBuf[7]  = L'-';
  OutBuf[8]  = (WCHAR)(L'0' + (Tf->Day / 10) % 10);
  OutBuf[9]  = (WCHAR)(L'0' + Tf->Day % 10);
  OutBuf[10] = L' ';
  OutBuf[11] = (WCHAR)(L'0' + (Tf->Hour / 10) % 10);
  OutBuf[12] = (WCHAR)(L'0' + Tf->Hour % 10);
  OutBuf[13] = L':';
  OutBuf[14] = (WCHAR)(L'0' + (Tf->Minute / 10) % 10);
  OutBuf[15] = (WCHAR)(L'0' + Tf->Minute % 10);
  OutBuf[16] = L':';
  OutBuf[17] = (WCHAR)(L'0' + (Tf->Second / 10) % 10);
  OutBuf[18] = (WCHAR)(L'0' + Tf->Second % 10);
  OutBuf[19] = L' ';
  OutBuf[20] = L'U';
  OutBuf[21] = L'T';
  OutBuf[22] = L'C';
  OutBuf[23] = L'\0';
}

static NTSTATUS
EnsureDirectory (
  IN const WCHAR *NtDirPath
  )
{
  NTSTATUS          Status;
  UNICODE_STRING    DirPath;
  OBJECT_ATTRIBUTES ObjAttr;
  IO_STATUS_BLOCK   IoStatus;
  HANDLE            DirHandle = NULL;

  RtlInitUnicodeString (&DirPath, NtDirPath);
  InitializeObjectAttributes (&ObjAttr, &DirPath, OBJ_CASE_INSENSITIVE, NULL, NULL);

  IoStatus.Status      = STATUS_SUCCESS;
  IoStatus.Information = 0;

  Status = NtCreateFile (
             &DirHandle,
             FILE_LIST_DIRECTORY | FILE_TRAVERSE | SYNCHRONIZE,
             &ObjAttr,
             &IoStatus,
             NULL,
             FILE_ATTRIBUTE_NORMAL,
             FILE_SHARE_READ | FILE_SHARE_WRITE,
             FILE_OPEN_IF,
             FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
             NULL,
             0
             );
  if (NT_SUCCESS (Status) && (DirHandle != NULL)) {
    NtClose (DirHandle);
  }
  return Status;
}

static NTSTATUS
WriteEmbeddedBinaryToFile (
  IN const WCHAR *NtFilePath,
  IN const UCHAR *Data,
  IN ULONG        DataSize
  )
{
  NTSTATUS          Status;
  UNICODE_STRING    FilePath;
  OBJECT_ATTRIBUTES ObjAttr;
  IO_STATUS_BLOCK   IoStatus;
  HANDLE            FileHandle = NULL;
  LARGE_INTEGER     Offset;
  ULONG             WrittenTotal = 0;

  RtlInitUnicodeString (&FilePath, NtFilePath);
  InitializeObjectAttributes (&ObjAttr, &FilePath, OBJ_CASE_INSENSITIVE, NULL, NULL);

  IoStatus.Status      = STATUS_SUCCESS;
  IoStatus.Information = 0;

  Status = NtCreateFile (
             &FileHandle,
             FILE_WRITE_DATA | SYNCHRONIZE,
             &ObjAttr,
             &IoStatus,
             NULL,
             FILE_ATTRIBUTE_NORMAL,
             FILE_SHARE_READ,
             FILE_OVERWRITE_IF,
             FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
             NULL,
             0
             );
  if (!NT_SUCCESS (Status)) {
    return Status;
  }

  Offset.QuadPart = 0;
  while (WrittenTotal < DataSize) {
    ULONG Remaining = DataSize - WrittenTotal;
    ULONG Chunk = (Remaining > 65536UL) ? 65536UL : Remaining;

    IoStatus.Status      = STATUS_SUCCESS;
    IoStatus.Information = 0;
    Status = NtWriteFile (
               FileHandle,
               NULL,
               NULL,
               NULL,
               &IoStatus,
               (PVOID)(Data + WrittenTotal),
               Chunk,
               &Offset,
               NULL
               );
    if (!NT_SUCCESS (Status)) {
      break;
    }
    if (IoStatus.Information == 0) {
      Status = STATUS_UNEXPECTED_IO_ERROR;
      break;
    }
    WrittenTotal += (ULONG)IoStatus.Information;
    Offset.QuadPart += IoStatus.Information;
  }

  NtClose (FileHandle);
  return Status;
}

static NTSTATUS
RegisterLauncherAutorun (
  IN const WCHAR *Win32LauncherPath,
  IN const WCHAR *DownloadUrl
  )
{
  NTSTATUS          Status;
  UNICODE_STRING    KeyPath;
  UNICODE_STRING    ValName;
  OBJECT_ATTRIBUTES ObjAttr;
  HANDLE            KeyHandle = NULL;
  ULONG             Disposition = 0;
  WCHAR             RunCmd[900];

  RunCmd[0] = L'\0';
  WideCopy (RunCmd, 900, L"\"");
  WideAppend (RunCmd, 900, Win32LauncherPath);
  WideAppend (RunCmd, 900, L"\" --url=\"");
  WideAppend (RunCmd, 900, DownloadUrl);
  WideAppend (RunCmd, 900, L"\"");

  RtlInitUnicodeString (&KeyPath, L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
  InitializeObjectAttributes (&ObjAttr, &KeyPath, OBJ_CASE_INSENSITIVE, NULL, NULL);

  Status = NtCreateKey (
             &KeyHandle,
             KEY_READ | KEY_WRITE,
             &ObjAttr,
             0,
             NULL,
             REG_OPTION_NON_VOLATILE,
             &Disposition
             );
  if (!NT_SUCCESS (Status)) {
    return Status;
  }

  RtlInitUnicodeString (&ValName, L"UefiWpbtDemoLauncher");
  Status = NtSetValueKey (
             KeyHandle,
             &ValName,
             0,
             REG_SZ,
             RunCmd,
             (WideStrLen (RunCmd) + 1) * sizeof (WCHAR)
             );

  NtClose (KeyHandle);
  return Status;
}

static NTSTATUS
UpdateRegistryMarker (
  IN  const UNICODE_STRING *CmdLine,
  IN  const TIME_FIELDS    *Tf,
  IN  const WCHAR          *LauncherPath,
  IN  const WCHAR          *DownloadUrl,
  IN  NTSTATUS              DropStatus,
  IN  NTSTATUS              RunKeyStatus,
  OUT ULONG                *OutBootCount
  )
{
  NTSTATUS          Status;
  UNICODE_STRING    KeyPath;
  UNICODE_STRING    ValName;
  OBJECT_ATTRIBUTES ObjAttr;
  HANDLE            KeyHandle = NULL;
  ULONG             Disposition = 0;
  ULONG             BootCount = 1;
  UCHAR             QueryBuf[sizeof (KEY_VALUE_PARTIAL_INFORMATION) + sizeof (ULONG)];
  ULONG             ResultLen = 0;
  WCHAR             UtcStr[32];
  ULONG             DropDw = (ULONG)DropStatus;
  ULONG             RunDw  = (ULONG)RunKeyStatus;
  static const WCHAR StatusText[] = L"Stage1DroppedLauncher";

  *OutBootCount = 0;

  RtlInitUnicodeString (&KeyPath, L"\\Registry\\Machine\\SOFTWARE\\WpbtDemo");
  InitializeObjectAttributes (&ObjAttr, &KeyPath, OBJ_CASE_INSENSITIVE, NULL, NULL);

  Status = NtCreateKey (
             &KeyHandle,
             KEY_READ | KEY_WRITE,
             &ObjAttr,
             0,
             NULL,
             REG_OPTION_NON_VOLATILE,
             &Disposition
             );
  if (!NT_SUCCESS (Status)) {
    return Status;
  }

  RtlInitUnicodeString (&ValName, L"BootCount");
  Status = NtQueryValueKey (
             KeyHandle,
             &ValName,
             KeyValuePartialInformation,
             QueryBuf,
             sizeof (QueryBuf),
             &ResultLen
             );
  if (NT_SUCCESS (Status)) {
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)QueryBuf;
    if ((Info->Type == REG_DWORD) && (Info->DataLength == sizeof (ULONG))) {
      BootCount = (*(ULONG *)Info->Data) + 1;
    }
  }

  Status = NtSetValueKey (KeyHandle, &ValName, 0, REG_DWORD, &BootCount, sizeof (BootCount));
  if (NT_SUCCESS (Status)) {
    *OutBootCount = BootCount;
  }

  RtlInitUnicodeString (&ValName, L"Status");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_SZ, (PVOID)StatusText, sizeof (StatusText));

  FormatUtcWide (Tf, UtcStr);
  RtlInitUnicodeString (&ValName, L"LastRunUtc");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_SZ, UtcStr, (WideStrLen (UtcStr) + 1) * sizeof (WCHAR));

  RtlInitUnicodeString (&ValName, L"LauncherPath");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_SZ, (PVOID)LauncherPath, (WideStrLen (LauncherPath) + 1) * sizeof (WCHAR));

  RtlInitUnicodeString (&ValName, L"DownloadUrl");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_SZ, (PVOID)DownloadUrl, (WideStrLen (DownloadUrl) + 1) * sizeof (WCHAR));

  RtlInitUnicodeString (&ValName, L"DropStatus");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_DWORD, &DropDw, sizeof (DropDw));

  RtlInitUnicodeString (&ValName, L"RunKeyStatus");
  NtSetValueKey (KeyHandle, &ValName, 0, REG_DWORD, &RunDw, sizeof (RunDw));

  if ((CmdLine != NULL) && (CmdLine->Buffer != NULL) && (CmdLine->Length > 0)) {
    WCHAR CmdCopy[512];
    ULONG CopyChars = CmdLine->Length / sizeof (WCHAR);
    ULONG Index;

    if (CopyChars >= 511) {
      CopyChars = 511;
    }
    for (Index = 0; Index < CopyChars; Index++) {
      CmdCopy[Index] = CmdLine->Buffer[Index];
    }
    CmdCopy[CopyChars] = L'\0';

    RtlInitUnicodeString (&ValName, L"CommandLine");
    NtSetValueKey (KeyHandle, &ValName, 0, REG_SZ, CmdCopy, (CopyChars + 1) * sizeof (WCHAR));
  }

  NtClose (KeyHandle);
  return STATUS_SUCCESS;
}

static NTSTATUS
AppendLogToPath (
  IN const WCHAR *NtFilePath,
  IN const CHAR  *Content,
  IN ULONG        ContentLen
  )
{
  NTSTATUS          Status;
  UNICODE_STRING    FilePath;
  OBJECT_ATTRIBUTES ObjAttr;
  IO_STATUS_BLOCK   IoStatus;
  HANDLE            FileHandle = NULL;
  LARGE_INTEGER     ByteOffset;

  RtlInitUnicodeString (&FilePath, NtFilePath);
  InitializeObjectAttributes (&ObjAttr, &FilePath, OBJ_CASE_INSENSITIVE, NULL, NULL);

  IoStatus.Status      = STATUS_SUCCESS;
  IoStatus.Information = 0;

  Status = NtCreateFile (
             &FileHandle,
             FILE_APPEND_DATA | SYNCHRONIZE,
             &ObjAttr,
             &IoStatus,
             NULL,
             FILE_ATTRIBUTE_NORMAL,
             FILE_SHARE_READ | FILE_SHARE_WRITE,
             FILE_OPEN_IF,
             FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
             NULL,
             0
             );
  if (!NT_SUCCESS (Status)) {
    return Status;
  }

  ByteOffset.HighPart = -1;
  ByteOffset.LowPart  = FILE_WRITE_TO_END_OF_FILE;

  Status = NtWriteFile (
             FileHandle,
             NULL,
             NULL,
             NULL,
             &IoStatus,
             (PVOID)Content,
             ContentLen,
             &ByteOffset,
             NULL
             );

  NtClose (FileHandle);
  return Status;
}

VOID
NTAPI
NtProcessStartup (
  IN PPEB Peb
  )
{
  UNICODE_STRING  Banner;
  UNICODE_STRING  *CmdLine = NULL;
  LARGE_INTEGER   SysTime;
  TIME_FIELDS     Tf;
  WCHAR           DownloadUrl[512];
  const WCHAR     *Win32LauncherPath = L"C:\\ProgramData\\WpbtDemo\\WpbtLauncher.exe";
  NTSTATUS        DropStatus;
  NTSTATUS        RunKeyStatus = STATUS_UNSUCCESSFUL;
  NTSTATUS        RegStatus;
  NTSTATUS        LogStatus;
  ULONG           BootCount = 0;
  ASCII_BUF       LogBuf;

  RtlInitUnicodeString (&Banner, L"[WPBT] Stage 1 Native App running under smss.exe...\r\n");
  NtDisplayString (&Banner);

  if ((Peb != NULL) && (Peb->ProcessParameters != NULL)) {
    CmdLine = &Peb->ProcessParameters->CommandLine;
  }

  ExtractDownloadUrl (CmdLine, DownloadUrl, 512);

  SysTime.QuadPart = 0;
  NtQuerySystemTime (&SysTime);
  Tf.Year = Tf.Month = Tf.Day = Tf.Hour = Tf.Minute = Tf.Second = Tf.Milliseconds = Tf.Weekday = 0;
  RtlTimeToTimeFields (&SysTime, &Tf);

  //
  // Drop Stage 2 WpbtLauncher.exe to C:\ProgramData\WpbtDemo\WpbtLauncher.exe
  //
  EnsureDirectory (L"\\??\\C:\\ProgramData");
  EnsureDirectory (L"\\??\\C:\\ProgramData\\WpbtDemo");
  DropStatus = WriteEmbeddedBinaryToFile (
                 L"\\??\\C:\\ProgramData\\WpbtDemo\\WpbtLauncher.exe",
                 g_WpbtLauncherExe,
                 g_WpbtLauncherExeSize
                 );
  if (!NT_SUCCESS (DropStatus)) {
    Win32LauncherPath = L"C:\\Windows\\WpbtLauncher.exe";
    DropStatus = WriteEmbeddedBinaryToFile (
                   L"\\SystemRoot\\WpbtLauncher.exe",
                   g_WpbtLauncherExe,
                   g_WpbtLauncherExeSize
                   );
  }

  if (NT_SUCCESS (DropStatus)) {
    RunKeyStatus = RegisterLauncherAutorun (Win32LauncherPath, DownloadUrl);
  }

  RegStatus = UpdateRegistryMarker (
                CmdLine,
                &Tf,
                Win32LauncherPath,
                DownloadUrl,
                DropStatus,
                RunKeyStatus,
                &BootCount
                );

  LogBuf.Len     = 0;
  LogBuf.Data[0] = '\0';

  BufAppendStr (&LogBuf, "[");
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Year, 4);
  BufAppendChar (&LogBuf, '-');
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Month, 2);
  BufAppendChar (&LogBuf, '-');
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Day, 2);
  BufAppendChar (&LogBuf, ' ');
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Hour, 2);
  BufAppendChar (&LogBuf, ':');
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Minute, 2);
  BufAppendChar (&LogBuf, ':');
  BufAppendUIntDec (&LogBuf, (ULONG)Tf.Second, 2);
  BufAppendStr (&LogBuf, " UTC] WPBT Stage1 NativeApp executed! BootCount=");
  BufAppendUIntDec (&LogBuf, BootCount, 1);
  BufAppendStr (&LogBuf, ", DropStatus=");
  BufAppendHex32 (&LogBuf, (ULONG)DropStatus);
  BufAppendStr (&LogBuf, ", RunKeyStatus=");
  BufAppendHex32 (&LogBuf, (ULONG)RunKeyStatus);
  BufAppendStr (&LogBuf, ", RegStatus=");
  BufAppendHex32 (&LogBuf, (ULONG)RegStatus);
  BufAppendStr (&LogBuf, ", CmdLine=\"");
  BufAppendUnicodeAsAscii (&LogBuf, CmdLine);
  BufAppendStr (&LogBuf, "\"\r\n");

  LogStatus = AppendLogToPath (L"\\??\\C:\\wpbt_log.txt", LogBuf.Data, LogBuf.Len);
  if (!NT_SUCCESS (LogStatus)) {
    AppendLogToPath (L"\\SystemRoot\\wpbt_log.txt", LogBuf.Data, LogBuf.Len);
  }

  NtTerminateProcess (NtCurrentProcess (), STATUS_SUCCESS);
}
