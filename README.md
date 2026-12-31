# FATX for Windows

**English** | [Français](README.fr.md)

Windows 10 and 11 (x64) driver for Xbox (FATX) and Xbox 360 (XTAF) disks: read, write, automatic mounting, repair and formatting.

**Still being tested.** Test signature only: Windows must be in test mode. See [ETAT.md](ETAT.md) (in French) for what has been checked and what has not. Do not use this driver yet on a disk that you have no copy of.

- `driver/fsd/`: `fatxfsd.sys`, the file system, derived from Microsoft's fastfat sample (MS-PL license)
- `driver/vol/`: `fatxvol.sys`, which finds the partitions of the console and creates the volumes
- `driver/fmt/`: `ufatx.dll`, formatting for VolFormat, and checking
- `driver/journal/`: volume journal and event log ([details](driver/journal/README.md))
- `core/`: FATX core in C99, independent of the operating system
- `setup/`: installer
- `tools/fatxtool.c`: tool for disk images; `make` builds it, `make check` runs the core tests
- `tests/`: fake kernel, simulated power cuts, tests on real Windows

## Commands
`fatxctl`, in an administrator command prompt:

| Command | Effect |
|---|---|
| `fatxctl optimize X:` | TRIM on an SSD, defragmentation on a hard disk |
| `fatxctl analyze X:` | how fragmented the volume is; changes nothing |
| `fatxctl trim X:` or `defrag X:` | one or the other, whatever the type of the disk |
| `fatxctl maintain` | what the scheduled task does: optimizes the volumes that need it; `maintain no` turns it off |
| `fatxctl check X:` or `repair X:` | checks or repairs the volume |
| `fatxctl letter X: Y:` | changes the drive letter of a console disk |
| `fatxctl attach image` or `detach image` | attaches or detaches a disk image as a disk |

Messages follow the language of Windows: French on a French Windows, English otherwise. Every command has an English and a French name, and both always work.

Windows' `chkdsk X:` also works, with `/F` to repair and `/X` to close open files first, thanks to VolFormat 1.1 or later. It first says that the file system is RAW, which is normal. `chkdsk` and `defrag` of Windows are neither replaced nor intercepted, and `defrag` does not know FATX yet.

## Links
Symbolic links, junctions and shortcuts work on Windows with this driver. `mklink /J` only accepts NTFS, so the driver answers "NTFS" to `cmd.exe` only, and "FATX" to every other program. FATX has no provision for links: the console sees a small system file or a folder instead. Hard links are refused, as on FAT32 and exFAT: if two names shared the same clusters, the console would destroy the content when deleting one of them.

## Repair
Repair follows Windows' `chkdsk` on FAT: data that no folder lists any more is never erased. It becomes files (`FILE0000.CHK`), or folders that keep their names (`DIR0000.CHK`), in a `FOUND.000` folder in the root. If there is not enough room, it is left as it is and the repair says so. These names are valid on the console.

## Disks reused by another system
A FATX header can outlive a reformatting. The driver ignores the volume, and writes nothing, if the signature of another system is there (LUKS, BitLocker, Linux RAID, LVM, ZFS, Btrfs, ext and others), or if neither the table nor the root folder confirm the header.

**Disk encrypted as a whole.** VeraCrypt leaves no signature, and its quick option leaves an old FATX partition of a console disk in its usual place. The driver recognizes the encrypted start of the disk, which looks random, and then ignores these usual places.

## Partition resized by another tool
A FATX volume cannot be extended or shrunk. The place of the root folder depends on the size of the partition, and nothing in the volume records that size. If a partition tool changes the size without adapting the volume, the driver finds the real root folder and mounts the volume read-only: the files stay readable, except what lies after the end of a partition that was shrunk. Nothing is written, `chkdsk` and `fatxctl repair` refuse to repair and give the reason, and the volume is not reported as damaged. Give the partition its original size back and the volume works as before, or copy the files and format it again.

## Encrypted volumes
FATX works inside a volume unlocked by BitLocker or by another encryption program. The driver decrypts nothing and never writes on a disk that is still locked. Tested with VeraCrypt 1.26.31, container in a file and whole partition: format, read, write, check, repair window of Windows, defragmentation, TRIM, unmount, forced unmount with open files. Tested with BitLocker: format, volume filled up, locked, unlocked and read again, check, repair, optimization.

- **Optimization**: `fatxctl optimize`, `defrag` and `trim` work when you start them. A volume in a file does not tell its type of disk: use `fatxctl defrag`. The scheduled task leaves such a volume alone unless VeraCrypt allows it (*Allow Windows Disk Defragmenter to defragment non-system partition/drive*), as Windows does for NTFS.
- **Hidden volume**: writing, defragmentation and TRIM on the outer volume can destroy it, whatever the file system.
- **TRIM**: VeraCrypt passes it on only for an encrypted partition or disk, with its option *Allow TRIM command for non-system SSD partition/drive*. Without the option it accepts the command and does nothing, and `fatxctl` says so.
- **Unplugging**: the volume stays valid. A write that Windows keeps in memory is lost if the disk is removed before it is made, as on NTFS. Windows then shows its "delayed write failed" message, and the driver returns an error to the next program that flushes a file of this volume, and to every write while the disk is missing. With its default settings, VeraCrypt does not pass on the order to empty the cache of the disk itself: so a power loss can also lose what the disk itself had not written yet. Since version 1.26.30, bit 0x2000 of the value `VeraCryptConfig` (`HKLM\SYSTEM\CurrentControlSet\Services\veracrypt`) makes it pass the order on. Unplugging is tested with this setting, a power loss is not. Dismount the volume before you unplug the disk.
- **VeraCrypt hidden volume**: writing to the outer volume can destroy the hidden one, with any file system, and no driver can see it. Mount the outer volume with the VeraCrypt option *Protect hidden volume against damage caused by writing to outer volume* (*Mount Options*). Not tested with FATX.
- **BitLocker**: encrypt an ordinary partition first, then format the unlocked volume as FATX. Windows refuses to encrypt a volume that is already FATX. BitLocker keeps four areas inside the volume (about 200 KB, or more than 5 MB with BitLocker To Go, used for USB keys) and discards what is written there: formatting marks them as bad clusters, so no file uses them. A volume that does not avoid them, for example one copied from a disk image, is mounted read-only. Repair marks these areas if they are free. If files already use them, that data is lost: repair names the files, writes nothing, and asks you to copy the files and format again. At each mount, Windows may log BitLocker events 24615 and 24655: BitLocker tries to create its own files, whose names exceed the 42 characters allowed by FATX. In our tests no data was lost and the four areas did not move. For the same reason, Windows refuses to turn BitLocker off on a FATX volume (error 0x8007007B): the volume stays encrypted and the files are untouched. To remove BitLocker, copy the files elsewhere, then format the partition again. If the driver cannot read the disk under a volume where BitLocker may be active, it mounts the volume read-only.

## Return codes of fatxctl
`fatxctl` never asks a question. `optimize`, `trim` and `defrag` return: 0 done, 1 failure, 2 wrong syntax, 3 unknown disk type, 4 an optimization is already running on this disk. Volumes whose disk Windows does not give (images, encrypted volumes) are optimized one at a time. `maintain` leaves a busy disk for later and returns 0. `check` and `repair` return: 0 healthy, 1 repaired, 2 harmless problems, 3 serious problems or check impossible.

## Contributing
This project is open source. You can reuse it, modify it and share it. If possible, propose your changes here, with an issue or a pull request, so that everyone benefits.

## Credits
This driver exists because of the work of others:

- **Microsoft**: the [fastfat sample](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/fastfat-file-system-driver/), on which `fatxfsd.sys` is built ([MS-PL license](driver/fsd/LICENSE-MS-PL.txt), copyright notices kept).
- **[Free60](https://free60.org/System-Software/Systems/FATX/)** and **[XboxDevWiki](https://xboxdevwiki.net/FATX)**, and everyone who wrote there: the description of the format and the location of the partitions.
- **Matt Borgerson and the contributors of [libfatx](https://github.com/XboxDev/fatx)** (GPL-2.0), and the contributors of **[FATX Bridge](https://github.com/Lomzlomz/fatx-bridge)** (MIT): read to understand the format. No code was copied.
- **[Eaton Works](https://fatxplorer.eaton-works.com/fatx-file-system-limitations-reference/)**, author of FATXplorer: the reference of the limits of FATX.
- **[VolFormat](https://github.com/Alfly-Alyx/VolFormat)**: its SDK, for formatting and for `chkdsk`.
- **[NSIS](https://nsis.sourceforge.io/)**: the installer.

## License
Two licenses, neither needs permission to reuse the code:

| Files | License |
|---|---|
| Everything not listed below: `core/`, `driver/vol/`, `driver/journal/`, `setup/`, `tools/`, `tests/`, the scripts, and in `driver/fsd/` the files `fatxjrnl.c`, `fatxlink.c`, `fatxsup.c`, `fatxsup.h` and `fatxtrim.c` | [MIT](LICENSE) |
| `driver/fsd/`, all other files: Microsoft's fastfat sample and its modifications for FATX | [MS-PL](driver/fsd/LICENSE-MS-PL.txt) |
| `driver/fmt/volume.c`, `volume.h`, `volfmt.h` and `volchk.h`: taken from VolFormat | [MIT, VolFormat](driver/fmt/LICENSE-VolFormat-sdk.txt) |

`fatxfsd.sys` contains code under both MS-PL and MIT. The installer puts the three texts in the installation folder.
