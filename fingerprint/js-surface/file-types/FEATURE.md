# fingerprint/js-surface/file-types

Category: spoof
Prefs: `zoom.stealth.fpp.hw_seed` (read through `mozilla::gfx::StealthEngineActive()`)
Test: gtest `StealthContentTypes.TheTablesOfTheHostAreNotRead` and `StealthContentTypes.TheTypesFollowTheOrderOfFirefoxOnWindows`
(`uriloader/exthandler/tests/gtest/TestStealthContentTypes.cpp`); wrapper
`tests/test_a_chosen_file_has_the_type_a_windows_machine_gives_it_e2e.py::test_a_chosen_file_has_the_type_a_windows_machine_gives_it`
(on Windows against retail Firefox in the same run)

## What it does

`File.type` of a chosen or dropped file, and the `Content-Type` of its part in a multipart body, come from
`nsExternalHelperAppService::GetTypeFromExtension`: Firefox's default entries, then the operating system, then its extra entries. A Linux
build asked the desktop of the host, so it answered types that no Firefox for Windows answers (`a.zip` as `application/zip`, the extension `md` as
`text/markdown`). A declared machine takes the step of the operating system from a table of Windows on every build.

The table is the `Content Type` of every `.<extension>` class in the `SOFTWARE` hive of a clean Windows 11 image: Windows 11 Enterprise
Evaluation, build 10.0.26300.9457, 200 extensions. The edition read is Enterprise. The source, with the sha256 of the ISO and of the hive,
is in the header of `StealthWindowsContentTypes.tsv`; `gen_stealth_content_types.py` writes `StealthWindowsContentTypes.inc` from it, and
`--check` fails when the two do not agree or the rows are not the pinned ones.

A program installed on a Windows machine (an office suite, an archiver) can give an extension a type of its own. The declared machine keeps
the answers of the clean Windows for those extensions, by choice.

## Hooks in Mozilla files

- `uriloader/exthandler/nsExternalHelperAppService.cpp` (`nsExternalHelperAppService::GetMIMETypeFromOSForExtension`, guard at its head):
  a declared machine returns the type of the table.
- `uriloader/exthandler/win/nsOSHelperAppService.cpp` (the Windows override of the same method, guard at its head): the same, in place of
  `HKEY_CLASSES_ROOT`.
- `uriloader/exthandler/moz.build`: registers `StealthWindowsContentTypes.cpp`.
- `uriloader/exthandler/tests/gtest/moz.build`: registers `TestStealthContentTypes.cpp`.

On Windows the download path asks the same method (`GetByExtension`), so it reads the table too and gets nothing for an extension outside it;
no page reads that. Downloads on Linux are unchanged.

## Our own files

- `uriloader/exthandler/StealthWindowsContentTypes.h`, `StealthWindowsContentTypes.cpp`
- `uriloader/exthandler/StealthWindowsContentTypes.tsv`, `StealthWindowsContentTypes.inc`
- `uriloader/exthandler/gen_stealth_content_types.py`
- `uriloader/exthandler/tests/gtest/TestStealthContentTypes.cpp`

## Shape

chosen: hooks=8 files=4 removed=0 conflicts=0; a call that wraps the question to the operating system in `GetTypeFromExtension`: hooks=3
files=3 removed=1 conflicts=0; why the two guards: the type is born where Firefox asks the system, so every caller of the method reads it,
and no line of Mozilla is rewritten.
