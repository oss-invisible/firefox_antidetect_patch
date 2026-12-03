# fingerprint/js-surface/gzip-os-code

Category: build
Prefs: none read directly
Test: gtest StealthGzipHeader.HelloIsTheBytesOfRetailWindows (modules/zlib/src/stealth-gtest/TestStealthGzipHeader.cpp, in the candidate filter): the 25 bytes FormatZlib.cpp's gzip deflate gives for "hello" are the bytes retail Firefox 159 writes on Windows, the OS byte 10 among them

## What it does

CompressionStream('gzip') writes the gzip header of the in-tree zlib, and its OS byte (deflate.c, `put_byte(s, OS_CODE)`) is 3 on every platform but Windows ("assume Unix", zutil.h), 10 on Windows. A page reads that byte back from the compressed output, so the byte tells a Linux build from the retail Windows Firefox it imitates. `StealthZlibOsCode.mozbuild` defines OS_CODE as 10 for modules/zlib/src on every platform; on Windows the define is the same token as zutil.h's and the build is unchanged. One include line at the end of moz.build brings the file in, and the file also registers the gtest directory `stealth-gtest`.

## Hooks in Mozilla files

- `modules/zlib/src/moz.build` (end of modules/zlib/src/moz.build, after the -Wno-deprecated-non-prototype CFLAGS (include of StealthZlibOsCode.mozbuild), already-hook): One include line of StealthZlibOsCode.mozbuild, which defines OS_CODE as 10 for the in-tree zlib (the OS byte of the gzip header CompressionStream writes: 10 as retail Firefox on Windows, where zutil.h gives 3 on every other platform) and registers the gtest directory stealth-gtest.

## Our own files

- `modules/zlib/src/StealthZlibOsCode.mozbuild`
- `modules/zlib/src/stealth-gtest/TestStealthGzipHeader.cpp`
- `modules/zlib/src/stealth-gtest/moz.build`
