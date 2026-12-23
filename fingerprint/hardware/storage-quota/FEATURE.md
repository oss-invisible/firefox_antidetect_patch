# fingerprint/hardware/storage-quota

Category: spoof
Prefs: zoom.stealth.storage.disk_capacity_kib
Test: gtest:StealthDiskCapacity.TheDeclaredSizeInBytes, gtest:StealthDiskCapacity.UnsetPrefKeepsTheHostsVolume (the pure function); wrapper:tests/test_the_storage_quota_is_the_one_the_browser_enforces_e2e.py::test_the_quota_a_page_reads_is_the_one_a_write_meets (the wiring)

## What it does

The quota manager derives every storage limit (group limit, global limit, the quota of a persistent origin) from the size of the volume that holds the profile. That size is the declared `zoom.stealth.storage.disk_capacity_kib` (KiB) instead of the host's, so `navigator.storage.estimate()`, the writes the browser accepts and the eviction all follow one number. With the pref unset (-1) the host's volume is used. A change of the pref in a running browser computes the limit again.

## Hooks in Mozilla files

Own code in `dom/quota/StealthDiskCapacity.h` (header only).

- rewire, `GetTemporaryStorageLimit` (ActorsParent.cpp): `diskCapacity = StealthDiskCapacity(diskCapacity);` right after the system is asked for the capacity.
- notice, `QuotaManager::Observer::Initialize`: `StealthWatchDiskCapacity(&GetTemporaryStorageLimit);` registers the one pref callback; on a change it calls Mozilla's own function on the quota IO thread and writes `mTemporaryStorageLimit` under `mQuotaMutex`.
- member, `QuotaManager.h`: `friend struct StealthDiskCapacityWatch;` for that write.
- registration: the include in ActorsParent.cpp and the gtest in `dom/quota/test/gtest/moz.build`.

## Limit

The host's real free space is not changed: a declared volume larger than the free space behaves like a retail profile on a disk that is nearly full.
