/* Auto-generated x86-64 Win64 lazy-forwarding proxy stubs for dbghelp.dll */
.intel_syntax noprefix
.extern g_dbghelp_procs
.extern sj_resolve_dbghelp

.text
.p2align 4
.Lsj_dbghelp_slow:
  /* eax holds export index; preserve Win64 volatile arg regs and align stack */
  push rcx
  push rdx
  push r8
  push r9
  sub rsp, 40
  mov ecx, eax
  call sj_resolve_dbghelp
  add rsp, 40
  pop r9
  pop r8
  pop rdx
  pop rcx
  test rax, rax
  jz .Lsj_dbghelp_null
  jmp rax
.Lsj_dbghelp_null:
  xor eax, eax
  ret

.globl sj_dbghelp_stub_DbgHelpCreateUserDump
.p2align 4
sj_dbghelp_stub_DbgHelpCreateUserDump:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 0]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 0
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_DbgHelpCreateUserDumpW
.p2align 4
sj_dbghelp_stub_DbgHelpCreateUserDumpW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 8]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 1
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumDirTree
.p2align 4
sj_dbghelp_stub_EnumDirTree:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 16]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 2
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumDirTreeW
.p2align 4
sj_dbghelp_stub_EnumDirTreeW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 24]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 3
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumerateLoadedModules
.p2align 4
sj_dbghelp_stub_EnumerateLoadedModules:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 32]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 4
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumerateLoadedModules64
.p2align 4
sj_dbghelp_stub_EnumerateLoadedModules64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 40]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 5
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumerateLoadedModulesEx
.p2align 4
sj_dbghelp_stub_EnumerateLoadedModulesEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 48]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 6
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumerateLoadedModulesExW
.p2align 4
sj_dbghelp_stub_EnumerateLoadedModulesExW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 56]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 7
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_EnumerateLoadedModulesW64
.p2align 4
sj_dbghelp_stub_EnumerateLoadedModulesW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 64]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 8
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ExtensionApiVersion
.p2align 4
sj_dbghelp_stub_ExtensionApiVersion:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 72]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 9
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindDebugInfoFile
.p2align 4
sj_dbghelp_stub_FindDebugInfoFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 80]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 10
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindDebugInfoFileEx
.p2align 4
sj_dbghelp_stub_FindDebugInfoFileEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 88]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 11
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindDebugInfoFileExW
.p2align 4
sj_dbghelp_stub_FindDebugInfoFileExW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 96]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 12
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindExecutableImage
.p2align 4
sj_dbghelp_stub_FindExecutableImage:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 104]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 13
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindExecutableImageEx
.p2align 4
sj_dbghelp_stub_FindExecutableImageEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 112]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 14
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindExecutableImageExW
.p2align 4
sj_dbghelp_stub_FindExecutableImageExW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 120]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 15
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindFileInPath
.p2align 4
sj_dbghelp_stub_FindFileInPath:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 128]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 16
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_FindFileInSearchPath
.p2align 4
sj_dbghelp_stub_FindFileInSearchPath:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 136]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 17
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_GetTimestampForLoadedLibrary
.p2align 4
sj_dbghelp_stub_GetTimestampForLoadedLibrary:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 144]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 18
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImageDirectoryEntryToData
.p2align 4
sj_dbghelp_stub_ImageDirectoryEntryToData:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 152]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 19
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImageDirectoryEntryToDataEx
.p2align 4
sj_dbghelp_stub_ImageDirectoryEntryToDataEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 160]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 20
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImageNtHeader
.p2align 4
sj_dbghelp_stub_ImageNtHeader:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 168]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 21
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImageRvaToSection
.p2align 4
sj_dbghelp_stub_ImageRvaToSection:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 176]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 22
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImageRvaToVa
.p2align 4
sj_dbghelp_stub_ImageRvaToVa:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 184]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 23
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImagehlpApiVersion
.p2align 4
sj_dbghelp_stub_ImagehlpApiVersion:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 192]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 24
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_ImagehlpApiVersionEx
.p2align 4
sj_dbghelp_stub_ImagehlpApiVersionEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 200]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 25
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_MakeSureDirectoryPathExists
.p2align 4
sj_dbghelp_stub_MakeSureDirectoryPathExists:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 208]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 26
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_MiniDumpReadDumpStream
.p2align 4
sj_dbghelp_stub_MiniDumpReadDumpStream:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 216]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 27
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_MiniDumpWriteDump
.p2align 4
sj_dbghelp_stub_MiniDumpWriteDump:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 224]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 28
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SearchTreeForFile
.p2align 4
sj_dbghelp_stub_SearchTreeForFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 232]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 29
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SearchTreeForFileW
.p2align 4
sj_dbghelp_stub_SearchTreeForFileW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 240]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 30
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_StackWalk
.p2align 4
sj_dbghelp_stub_StackWalk:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 248]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 31
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_StackWalk64
.p2align 4
sj_dbghelp_stub_StackWalk64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 256]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 32
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_StackWalkEx
.p2align 4
sj_dbghelp_stub_StackWalkEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 264]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 33
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddSourceStream
.p2align 4
sj_dbghelp_stub_SymAddSourceStream:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 272]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 34
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddSourceStreamA
.p2align 4
sj_dbghelp_stub_SymAddSourceStreamA:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 280]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 35
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddSourceStreamW
.p2align 4
sj_dbghelp_stub_SymAddSourceStreamW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 288]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 36
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddSymbol
.p2align 4
sj_dbghelp_stub_SymAddSymbol:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 296]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 37
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddSymbolW
.p2align 4
sj_dbghelp_stub_SymAddSymbolW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 304]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 38
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymAddrIncludeInlineTrace
.p2align 4
sj_dbghelp_stub_SymAddrIncludeInlineTrace:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 312]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 39
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymCleanup
.p2align 4
sj_dbghelp_stub_SymCleanup:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 320]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 40
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymCompareInlineTrace
.p2align 4
sj_dbghelp_stub_SymCompareInlineTrace:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 328]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 41
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymDeleteSymbol
.p2align 4
sj_dbghelp_stub_SymDeleteSymbol:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 336]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 42
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymDeleteSymbolW
.p2align 4
sj_dbghelp_stub_SymDeleteSymbolW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 344]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 43
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumLines
.p2align 4
sj_dbghelp_stub_SymEnumLines:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 352]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 44
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumLinesW
.p2align 4
sj_dbghelp_stub_SymEnumLinesW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 360]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 45
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumProcesses
.p2align 4
sj_dbghelp_stub_SymEnumProcesses:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 368]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 46
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSourceFileTokens
.p2align 4
sj_dbghelp_stub_SymEnumSourceFileTokens:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 376]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 47
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSourceFiles
.p2align 4
sj_dbghelp_stub_SymEnumSourceFiles:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 384]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 48
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSourceFilesW
.p2align 4
sj_dbghelp_stub_SymEnumSourceFilesW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 392]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 49
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSourceLines
.p2align 4
sj_dbghelp_stub_SymEnumSourceLines:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 400]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 50
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSourceLinesW
.p2align 4
sj_dbghelp_stub_SymEnumSourceLinesW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 408]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 51
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSym
.p2align 4
sj_dbghelp_stub_SymEnumSym:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 416]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 52
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSymbols
.p2align 4
sj_dbghelp_stub_SymEnumSymbols:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 424]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 53
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSymbolsForAddr
.p2align 4
sj_dbghelp_stub_SymEnumSymbolsForAddr:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 432]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 54
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSymbolsForAddrW
.p2align 4
sj_dbghelp_stub_SymEnumSymbolsForAddrW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 440]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 55
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumSymbolsW
.p2align 4
sj_dbghelp_stub_SymEnumSymbolsW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 448]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 56
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumTypes
.p2align 4
sj_dbghelp_stub_SymEnumTypes:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 456]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 57
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumTypesByName
.p2align 4
sj_dbghelp_stub_SymEnumTypesByName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 464]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 58
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumTypesByNameW
.p2align 4
sj_dbghelp_stub_SymEnumTypesByNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 472]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 59
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumTypesW
.p2align 4
sj_dbghelp_stub_SymEnumTypesW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 480]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 60
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateModules
.p2align 4
sj_dbghelp_stub_SymEnumerateModules:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 488]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 61
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateModules64
.p2align 4
sj_dbghelp_stub_SymEnumerateModules64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 496]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 62
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateModulesW64
.p2align 4
sj_dbghelp_stub_SymEnumerateModulesW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 504]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 63
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateSymbols
.p2align 4
sj_dbghelp_stub_SymEnumerateSymbols:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 512]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 64
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateSymbols64
.p2align 4
sj_dbghelp_stub_SymEnumerateSymbols64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 520]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 65
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateSymbolsW
.p2align 4
sj_dbghelp_stub_SymEnumerateSymbolsW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 528]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 66
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymEnumerateSymbolsW64
.p2align 4
sj_dbghelp_stub_SymEnumerateSymbolsW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 536]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 67
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindDebugInfoFile
.p2align 4
sj_dbghelp_stub_SymFindDebugInfoFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 544]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 68
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindDebugInfoFileW
.p2align 4
sj_dbghelp_stub_SymFindDebugInfoFileW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 552]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 69
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindExecutableImage
.p2align 4
sj_dbghelp_stub_SymFindExecutableImage:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 560]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 70
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindExecutableImageW
.p2align 4
sj_dbghelp_stub_SymFindExecutableImageW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 568]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 71
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindFileInPath
.p2align 4
sj_dbghelp_stub_SymFindFileInPath:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 576]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 72
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFindFileInPathW
.p2align 4
sj_dbghelp_stub_SymFindFileInPathW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 584]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 73
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromAddr
.p2align 4
sj_dbghelp_stub_SymFromAddr:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 592]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 74
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromAddrW
.p2align 4
sj_dbghelp_stub_SymFromAddrW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 600]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 75
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromIndex
.p2align 4
sj_dbghelp_stub_SymFromIndex:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 608]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 76
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromIndexW
.p2align 4
sj_dbghelp_stub_SymFromIndexW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 616]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 77
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromInlineContext
.p2align 4
sj_dbghelp_stub_SymFromInlineContext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 624]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 78
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromInlineContextW
.p2align 4
sj_dbghelp_stub_SymFromInlineContextW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 632]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 79
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromName
.p2align 4
sj_dbghelp_stub_SymFromName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 640]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 80
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromNameW
.p2align 4
sj_dbghelp_stub_SymFromNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 648]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 81
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromToken
.p2align 4
sj_dbghelp_stub_SymFromToken:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 656]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 82
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFromTokenW
.p2align 4
sj_dbghelp_stub_SymFromTokenW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 664]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 83
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFunctionTableAccess
.p2align 4
sj_dbghelp_stub_SymFunctionTableAccess:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 672]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 84
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymFunctionTableAccess64
.p2align 4
sj_dbghelp_stub_SymFunctionTableAccess64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 680]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 85
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetExtendedOption
.p2align 4
sj_dbghelp_stub_SymGetExtendedOption:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 688]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 86
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetFileLineOffsets64
.p2align 4
sj_dbghelp_stub_SymGetFileLineOffsets64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 696]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 87
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetHomeDirectory
.p2align 4
sj_dbghelp_stub_SymGetHomeDirectory:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 704]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 88
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetHomeDirectoryW
.p2align 4
sj_dbghelp_stub_SymGetHomeDirectoryW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 712]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 89
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromAddr
.p2align 4
sj_dbghelp_stub_SymGetLineFromAddr:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 720]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 90
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromAddr64
.p2align 4
sj_dbghelp_stub_SymGetLineFromAddr64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 728]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 91
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromAddrW
.p2align 4
sj_dbghelp_stub_SymGetLineFromAddrW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 736]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 92
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromAddrW64
.p2align 4
sj_dbghelp_stub_SymGetLineFromAddrW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 744]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 93
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromInlineContext
.p2align 4
sj_dbghelp_stub_SymGetLineFromInlineContext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 752]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 94
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromInlineContextW
.p2align 4
sj_dbghelp_stub_SymGetLineFromInlineContextW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 760]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 95
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromName
.p2align 4
sj_dbghelp_stub_SymGetLineFromName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 768]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 96
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromName64
.p2align 4
sj_dbghelp_stub_SymGetLineFromName64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 776]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 97
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineFromNameW64
.p2align 4
sj_dbghelp_stub_SymGetLineFromNameW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 784]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 98
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineNext
.p2align 4
sj_dbghelp_stub_SymGetLineNext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 792]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 99
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineNext64
.p2align 4
sj_dbghelp_stub_SymGetLineNext64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 800]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 100
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLineNextW64
.p2align 4
sj_dbghelp_stub_SymGetLineNextW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 808]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 101
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLinePrev
.p2align 4
sj_dbghelp_stub_SymGetLinePrev:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 816]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 102
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLinePrev64
.p2align 4
sj_dbghelp_stub_SymGetLinePrev64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 824]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 103
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetLinePrevW64
.p2align 4
sj_dbghelp_stub_SymGetLinePrevW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 832]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 104
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleBase
.p2align 4
sj_dbghelp_stub_SymGetModuleBase:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 840]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 105
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleBase64
.p2align 4
sj_dbghelp_stub_SymGetModuleBase64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 848]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 106
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleInfo
.p2align 4
sj_dbghelp_stub_SymGetModuleInfo:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 856]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 107
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleInfo64
.p2align 4
sj_dbghelp_stub_SymGetModuleInfo64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 864]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 108
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleInfoW
.p2align 4
sj_dbghelp_stub_SymGetModuleInfoW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 872]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 109
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetModuleInfoW64
.p2align 4
sj_dbghelp_stub_SymGetModuleInfoW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 880]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 110
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetOmapBlockBase
.p2align 4
sj_dbghelp_stub_SymGetOmapBlockBase:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 888]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 111
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetOptions
.p2align 4
sj_dbghelp_stub_SymGetOptions:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 896]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 112
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetScope
.p2align 4
sj_dbghelp_stub_SymGetScope:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 904]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 113
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetScopeW
.p2align 4
sj_dbghelp_stub_SymGetScopeW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 912]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 114
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSearchPath
.p2align 4
sj_dbghelp_stub_SymGetSearchPath:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 920]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 115
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSearchPathW
.p2align 4
sj_dbghelp_stub_SymGetSearchPathW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 928]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 116
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFile
.p2align 4
sj_dbghelp_stub_SymGetSourceFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 936]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 117
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFileFromToken
.p2align 4
sj_dbghelp_stub_SymGetSourceFileFromToken:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 944]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 118
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFileFromTokenW
.p2align 4
sj_dbghelp_stub_SymGetSourceFileFromTokenW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 952]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 119
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFileToken
.p2align 4
sj_dbghelp_stub_SymGetSourceFileToken:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 960]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 120
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFileTokenW
.p2align 4
sj_dbghelp_stub_SymGetSourceFileTokenW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 968]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 121
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceFileW
.p2align 4
sj_dbghelp_stub_SymGetSourceFileW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 976]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 122
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceVarFromToken
.p2align 4
sj_dbghelp_stub_SymGetSourceVarFromToken:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 984]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 123
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSourceVarFromTokenW
.p2align 4
sj_dbghelp_stub_SymGetSourceVarFromTokenW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 992]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 124
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymFromAddr
.p2align 4
sj_dbghelp_stub_SymGetSymFromAddr:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1000]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 125
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymFromAddr64
.p2align 4
sj_dbghelp_stub_SymGetSymFromAddr64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1008]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 126
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymFromName
.p2align 4
sj_dbghelp_stub_SymGetSymFromName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1016]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 127
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymFromName64
.p2align 4
sj_dbghelp_stub_SymGetSymFromName64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1024]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 128
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymNext
.p2align 4
sj_dbghelp_stub_SymGetSymNext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1032]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 129
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymNext64
.p2align 4
sj_dbghelp_stub_SymGetSymNext64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1040]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 130
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymPrev
.p2align 4
sj_dbghelp_stub_SymGetSymPrev:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1048]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 131
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymPrev64
.p2align 4
sj_dbghelp_stub_SymGetSymPrev64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1056]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 132
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymbolFile
.p2align 4
sj_dbghelp_stub_SymGetSymbolFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1064]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 133
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetSymbolFileW
.p2align 4
sj_dbghelp_stub_SymGetSymbolFileW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1072]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 134
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetTypeFromName
.p2align 4
sj_dbghelp_stub_SymGetTypeFromName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1080]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 135
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetTypeFromNameW
.p2align 4
sj_dbghelp_stub_SymGetTypeFromNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1088]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 136
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetTypeInfo
.p2align 4
sj_dbghelp_stub_SymGetTypeInfo:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1096]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 137
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetTypeInfoEx
.p2align 4
sj_dbghelp_stub_SymGetTypeInfoEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1104]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 138
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymGetUnwindInfo
.p2align 4
sj_dbghelp_stub_SymGetUnwindInfo:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1112]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 139
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymInitialize
.p2align 4
sj_dbghelp_stub_SymInitialize:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1120]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 140
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymInitializeW
.p2align 4
sj_dbghelp_stub_SymInitializeW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1128]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 141
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymLoadModule
.p2align 4
sj_dbghelp_stub_SymLoadModule:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1136]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 142
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymLoadModule64
.p2align 4
sj_dbghelp_stub_SymLoadModule64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1144]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 143
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymLoadModuleEx
.p2align 4
sj_dbghelp_stub_SymLoadModuleEx:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1152]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 144
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymLoadModuleExW
.p2align 4
sj_dbghelp_stub_SymLoadModuleExW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1160]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 145
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymMatchFileName
.p2align 4
sj_dbghelp_stub_SymMatchFileName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1168]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 146
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymMatchFileNameW
.p2align 4
sj_dbghelp_stub_SymMatchFileNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1176]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 147
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymMatchString
.p2align 4
sj_dbghelp_stub_SymMatchString:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1184]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 148
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymMatchStringA
.p2align 4
sj_dbghelp_stub_SymMatchStringA:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1192]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 149
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymMatchStringW
.p2align 4
sj_dbghelp_stub_SymMatchStringW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1200]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 150
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymNext
.p2align 4
sj_dbghelp_stub_SymNext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1208]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 151
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymNextW
.p2align 4
sj_dbghelp_stub_SymNextW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1216]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 152
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymPrev
.p2align 4
sj_dbghelp_stub_SymPrev:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1224]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 153
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymPrevW
.p2align 4
sj_dbghelp_stub_SymPrevW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1232]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 154
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymQueryInlineTrace
.p2align 4
sj_dbghelp_stub_SymQueryInlineTrace:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1240]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 155
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRefreshModuleList
.p2align 4
sj_dbghelp_stub_SymRefreshModuleList:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1248]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 156
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRegisterCallback
.p2align 4
sj_dbghelp_stub_SymRegisterCallback:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1256]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 157
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRegisterCallback64
.p2align 4
sj_dbghelp_stub_SymRegisterCallback64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1264]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 158
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRegisterCallbackW64
.p2align 4
sj_dbghelp_stub_SymRegisterCallbackW64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1272]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 159
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRegisterFunctionEntryCallback
.p2align 4
sj_dbghelp_stub_SymRegisterFunctionEntryCallback:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1280]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 160
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymRegisterFunctionEntryCallback64
.p2align 4
sj_dbghelp_stub_SymRegisterFunctionEntryCallback64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1288]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 161
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSearch
.p2align 4
sj_dbghelp_stub_SymSearch:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1296]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 162
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSearchW
.p2align 4
sj_dbghelp_stub_SymSearchW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1304]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 163
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetContext
.p2align 4
sj_dbghelp_stub_SymSetContext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1312]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 164
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetExtendedOption
.p2align 4
sj_dbghelp_stub_SymSetExtendedOption:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1320]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 165
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetHomeDirectory
.p2align 4
sj_dbghelp_stub_SymSetHomeDirectory:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1328]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 166
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetHomeDirectoryW
.p2align 4
sj_dbghelp_stub_SymSetHomeDirectoryW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1336]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 167
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetOptions
.p2align 4
sj_dbghelp_stub_SymSetOptions:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1344]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 168
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetParentWindow
.p2align 4
sj_dbghelp_stub_SymSetParentWindow:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1352]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 169
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetScopeFromAddr
.p2align 4
sj_dbghelp_stub_SymSetScopeFromAddr:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1360]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 170
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetScopeFromIndex
.p2align 4
sj_dbghelp_stub_SymSetScopeFromIndex:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1368]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 171
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetScopeFromInlineContext
.p2align 4
sj_dbghelp_stub_SymSetScopeFromInlineContext:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1376]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 172
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetSearchPath
.p2align 4
sj_dbghelp_stub_SymSetSearchPath:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1384]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 173
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetSearchPathW
.p2align 4
sj_dbghelp_stub_SymSetSearchPathW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1392]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 174
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSetSymWithAddr64
.p2align 4
sj_dbghelp_stub_SymSetSymWithAddr64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1400]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 175
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvDeltaName
.p2align 4
sj_dbghelp_stub_SymSrvDeltaName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1408]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 176
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvDeltaNameW
.p2align 4
sj_dbghelp_stub_SymSrvDeltaNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1416]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 177
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexInfo
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexInfo:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1424]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 178
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexInfoW
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexInfoW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1432]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 179
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexString
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexString:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1440]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 180
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexStringW
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexStringW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1448]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 181
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexes
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexes:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1456]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 182
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetFileIndexesW
.p2align 4
sj_dbghelp_stub_SymSrvGetFileIndexesW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1464]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 183
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetSupplement
.p2align 4
sj_dbghelp_stub_SymSrvGetSupplement:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1472]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 184
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvGetSupplementW
.p2align 4
sj_dbghelp_stub_SymSrvGetSupplementW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1480]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 185
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvIsStore
.p2align 4
sj_dbghelp_stub_SymSrvIsStore:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1488]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 186
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvIsStoreW
.p2align 4
sj_dbghelp_stub_SymSrvIsStoreW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1496]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 187
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvStoreFile
.p2align 4
sj_dbghelp_stub_SymSrvStoreFile:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1504]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 188
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvStoreFileW
.p2align 4
sj_dbghelp_stub_SymSrvStoreFileW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1512]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 189
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvStoreSupplement
.p2align 4
sj_dbghelp_stub_SymSrvStoreSupplement:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1520]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 190
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymSrvStoreSupplementW
.p2align 4
sj_dbghelp_stub_SymSrvStoreSupplementW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1528]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 191
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymUnDName
.p2align 4
sj_dbghelp_stub_SymUnDName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1536]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 192
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymUnDName64
.p2align 4
sj_dbghelp_stub_SymUnDName64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1544]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 193
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymUnloadModule
.p2align 4
sj_dbghelp_stub_SymUnloadModule:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1552]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 194
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_SymUnloadModule64
.p2align 4
sj_dbghelp_stub_SymUnloadModule64:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1560]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 195
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_UnDecorateSymbolName
.p2align 4
sj_dbghelp_stub_UnDecorateSymbolName:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1568]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 196
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_UnDecorateSymbolNameW
.p2align 4
sj_dbghelp_stub_UnDecorateSymbolNameW:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1576]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 197
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_WinDbgExtensionDllInit
.p2align 4
sj_dbghelp_stub_WinDbgExtensionDllInit:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1584]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 198
  jmp .Lsj_dbghelp_slow

.globl sj_dbghelp_stub_wine_get_module_information
.p2align 4
sj_dbghelp_stub_wine_get_module_information:
  mov rax, QWORD PTR [rip + g_dbghelp_procs + 1592]
  test rax, rax
  jz 1f
  jmp rax
1:
  mov eax, 199
  jmp .Lsj_dbghelp_slow

