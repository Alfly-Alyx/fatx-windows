# FATX for Windows

**English** | [Français](README.fr.md)

Windows 10 and 11 (x64) driver for Xbox (FATX) and Xbox 360 (XTAF) disks: read, write, automatic mounting, repair and formatting.

**Still being tested.** Test signature only: Windows must be in test mode. See [ETAT.md](ETAT.md) (in French) for what has been checked and what has not. Do not use this driver yet on a disk that you have no copy of.

- `driver/fsd/`: `fatxfsd.sys`, the file system, derived from Microsoft's fastfat sample (MS-PL license)
- `driver/vol/`: `fatxvol.sys`, which finds the partitions of the console and creates the volumes
- `driver/fmt/`: `ufatx.dll`, formatting for VolFormat, and checking
- `driver/journal/`: volume journal and event log ([details](driver/journal/README.md))
- `core/`: FATX core in C99, independent of the operating system
- `driver/tasks/`: the three scheduled tasks
- `tools/fatxtool.c`: tool for disk images; `make` builds it, `make check` runs the core tests
- `tests/`: fake kernel, simulated power cuts, tests on real Windows

## Installation
By hand. No compiled version is published yet: `driver/files.sh` builds the files on Linux, in `build/files` (see the start of the script for what it needs).

1. Windows 10 or 11, x64. The driver only has a test signature: turn Secure Boot off, run `bcdedit /set testsigning on` as administrator, then restart.
2. In an administrator command prompt, in the folder that contains the files:

```bat
copy /y fatxfsd.sys %SystemRoot%\System32\drivers\
copy /y fatxvol.sys %SystemRoot%\System32\drivers\
copy /y ufatx.dll %SystemRoot%\System32\
mkdir "%ProgramFiles%\FATX for Windows"
copy /y fatxctl.exe "%ProgramFiles%\FATX for Windows\"
sc create fatxfsd type= filesys start= system group= "File System" binPath= \SystemRoot\System32\drivers\fatxfsd.sys DisplayName= "FATX for Windows"
sc create fatxvol type= kernel start= system depend= fatxfsd binPath= \SystemRoot\System32\drivers\fatxvol.sys DisplayName= "FATX for Windows (volumes)"
reg import fatx.reg
schtasks /Create /F /TN "FATX for Windows\Optimize" /XML optimisation.xml
schtasks /Create /F /TN "FATX for Windows\Alert" /XML alerte.xml
schtasks /Create /F /TN "FATX for Windows\Resume" /XML reprise.xml
sc start fatxvol
```

3. To format, and to use Windows' `chkdsk`, install [VolFormat](https://github.com/Alfly-Alyx/VolFormat/releases) 1.1 or later, then:

```bat
reg import volformat.reg
```

   Without VolFormat, the driver reads, writes and repairs all the same (`fatxctl repair X:`).

**Update.** Windows cannot unload a file system driver. In the folder of the new files, run these commands, restart, then delete the two `.old` files:

```bat
ren %SystemRoot%\System32\drivers\fatxfsd.sys fatxfsd.old
ren %SystemRoot%\System32\drivers\fatxvol.sys fatxvol.old
copy /y fatxfsd.sys %SystemRoot%\System32\drivers\
copy /y fatxvol.sys %SystemRoot%\System32\drivers\
copy /y ufatx.dll %SystemRoot%\System32\
copy /y fatxctl.exe "%ProgramFiles%\FATX for Windows\"
```

**Uninstallation.** Run these commands:

```bat
schtasks /Delete /F /TN "FATX for Windows\Optimize"
schtasks /Delete /F /TN "FATX for Windows\Alert"
schtasks /Delete /F /TN "FATX for Windows\Resume"
sc delete fatxvol
sc delete fatxfsd
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\EventLog\System\fatxfsd" /f
reg delete "HKLM\SYSTEM\CurrentControlSet\Services\EventLog\Application\FATX for Windows" /f
```

If you had added the entries of VolFormat:

```bat
reg delete HKLM\SOFTWARE\VolFormat\FileSystems\FATX /f
reg delete HKLM\SOFTWARE\VolFormat\FileSystems\XTAF /f
reg delete HKLM\SOFTWARE\VolFormat\Checkers\FATX /f
```

Restart, then delete the files. **Do not install again before this restart**: Windows would then remove the new services.

```bat
del %SystemRoot%\System32\drivers\fatxfsd.*
del %SystemRoot%\System32\drivers\fatxvol.*
del %SystemRoot%\System32\ufatx.dll
rmdir /s /q "%ProgramFiles%\FATX for Windows"
rmdir /s /q %SystemRoot%\Logs\FATX
```

## Commands
`fatxctl`, in an administrator command prompt:

| Command | Effect |
|---|---|
| `fatxctl optimize X:` | TRIM on an SSD, defragmentation on a hard disk |
| `fatxctl analyze X:` | how fragmented the volume is; changes nothing |
| `fatxctl trim X:` or `defrag X:` | one or the other, whatever the type of the disk |
| `fatxctl maintain` | what the scheduled task does: optimizes the volumes that need it, except removable media; `maintain no` turns it off |
| `fatxctl check X:` or `repair X:` | checks or repairs the volume |
| `fatxctl resize X: 500G` | extends or shrinks the volume and its partition; `min` or `max` instead of a size; without a size, shows the possible sizes. See *Resizing a volume* |
| `fatxctl alert` | if a volume is damaged, Windows offers again to repair it |
| `fatxctl letter X: Y:` | changes the drive letter of a console disk |
| `fatxctl bitlocker X:` | turns BitLocker on for a volume that already has files, see *BitLocker* |
| `fatxctl attach image` or `detach image` | attaches or detaches a disk image as a disk |

Messages follow the language of Windows: French on a French Windows, English otherwise. Every command has an English and a French name, and both always work.

Windows' `chkdsk X:` also works, with `/F` to repair and `/X` to close open files first, thanks to VolFormat 1.1 or later. It first says that the file system is RAW, which is normal. The driver neither replaces nor intercepts `chkdsk` and `defrag` of Windows.

`defrag X:` will work with FATX disks once the next version of VolFormat is installed: it will always install a common `defrag` command, which starts `fatxctl` for FATX. **That version is not published yet**, and VolFormat 1.1 does not contain this command. Until then, use `fatxctl optimize X:`.

## Links
Symbolic links, junctions and shortcuts work on Windows with this driver. `mklink /J` only accepts NTFS, so the driver answers "NTFS" to `cmd.exe` only, and "FATX" to every other program. FATX has no provision for links: the console sees a small system file or a folder instead. Hard links are refused, as on FAT32 and exFAT: if two names shared the same clusters, the console would destroy the content when deleting one of them.

## Speed and safety
The driver follows the removal policy that Windows keeps for each disk, as for NTFS and FAT32:

- **Quick removal** (usual setting of USB disks): writes are sent without waiting. The names and the table follow about one second after the last operation at most. While a file is being written, its size goes to the disk once per second and when the file is closed, always after the data: a cut during a copy can lose about the last second of the file being copied, and the volume stays valid. Small writes that are not whole blocks of 4 KB can wait longer in memory: up to 3 seconds were lost in the tests. Measured the same way, by reading the whole disk while an open file grows for 4 to 8 seconds, NTFS, FAT32 and exFAT lost everything written since the file was opened. When the virtual disk was detached instead, none of the four lost anything. A program that asks for direct writes (write-through) or for a flush (`FlushFileBuffers`) gets the size on the disk at once.
- **Better performance** (internal disks): Windows keeps writes in memory first. A power cut can lose the last seconds, as on NTFS. As on FAT32, a file written just before the cut can then have its full size but old content of the disk in place of its data; NTFS shows zeros there.

In both cases the order of the writes and the journal keep the volume valid: when the disk is plugged in again, the driver finishes or cancels what was in progress. What was not written yet is lost. Eject the disk before you unplug it to avoid this loss.

If the disk refuses a write that no program waits for any more, Windows shows its "delayed write failed" message, and event 50 in the System log gives the name of the file, or that of the volume for the names and the table. For the data of a file on an internal disk, Windows first keeps the data in memory and tries again without any message, as on NTFS, FAT32 and exFAT: only a program that asks for its data to be flushed gets the error at once. On a USB disk, the program that writes gets the error. If the disk still refuses when the volume is dismounted or when Windows shuts down, event 50 names each file whose data is lost.

A disk that refuses a request can also lose what its own cache had already accepted. So the driver keeps a copy of the names and of the table until they really are on the disk, and writes them again after a refusal: the volume stays usable, without mounting it again. The data of a file that Windows no longer has in memory cannot be written again: the next flush of that file (`FlushFileBuffers`) returns an error, once. A program that does not ask for this flush is not told. Tried in simulation only.

When Windows has no memory left, a request waits for one second at most, then returns an error that means that nothing was done: it can be sent again. A request that has already begun, the close of a file, a dismount and the shutdown of Windows wait for ten seconds at most. Names and the table stay in memory and are written later. Data that Windows writes by itself is tried again for five seconds. If the lack of memory lasts longer, the size of a file being closed, or data, can be lost: event 50 names the file, and the next flush (`FlushFileBuffers`) returns an error, once. Tried in simulation only.

The protection against unplugging costs some speed. Measured on the same virtual disk as NTFS, FAT32 and exFAT, on Windows Server 2022 and 2025. Copies of big files and reads are at the same level.

- **Small additions, each one flushed** (logs, databases): 23 to 37 % slower. The data must be on the disk before the size that announces it, so the cache of the disk is emptied twice instead of once.

## Damaged disk
Windows says that the disk needs a repair and offers to do it: when it is plugged in, while it is used if the driver finds a defect, and when a user logs on if the disk was already there. The repair is done by `ufatx.dll`. Event 55 in the System log gives the name of the volume.

- A defect is only known once the driver meets it: mounting does not read the whole volume. `fatxctl check X:` reads all of it.
- The request is for the whole disk. A folder of this disk that is open in Explorer is closed, and another damaged volume of the same console disk is reported again.
- There is no message for an image attached with `fatxctl`, nor for a volume that the driver cannot mount or must not write.
- Windows Server shows nothing.

## Repair
Repair follows Windows' `chkdsk` on FAT: data that no folder lists any more is never erased. It becomes files (`FILE0000.CHK`), or folders that keep their names (`DIR0000.CHK`), in a `FOUND.000` folder in the root. If there is not enough room, it is left as it is and the repair says so. These names are valid on the console.

## Disks reused by another system
A FATX header can outlive a reformatting. The driver ignores the volume, and writes nothing, if the signature of another system is there (LUKS, BitLocker, Linux RAID, LVM, ZFS, Btrfs, ext and others), or if neither the table nor the root folder confirm the header.

**Disk encrypted as a whole.** VeraCrypt leaves no signature, and its quick option leaves an old FATX partition of a console disk in its usual place. The driver recognizes the encrypted start of the disk, which looks random, and then ignores these usual places.

## Resizing a volume
In an administrator command prompt. Make a copy of the important files first, as before any change to a partition.

```bat
fatxctl resize X:
fatxctl resize X: 500G
```

The first command shows the possible sizes, the second changes the size: `M`, `G` or `T` (1 GB = 1024 MB), megabytes without a letter, or `min` and `max`. `fatxctl` changes the volume and its partition together.

- **The volume cannot be used during the operation**: close its files first. The place of the data depends on the size of the volume, so all the data is moved, whatever the change. The time depends on the amount of data.
- **Extending** uses the free space right after the partition. Another partition that follows must be moved or deleted with another tool first.
- **Shrinking** moves the files that are in the way. If they do not fit, or if an area reserved by BitLocker is in the part to remove, the command refuses and writes nothing.
- **If it is interrupted** (program stopped, disk unplugged, power cut), no file is lost, but Windows sees a disk without a file system, and may offer to format it. **Refuse.** The scheduled task `FATX for Windows\Resume` finishes the operation when the disk comes back; the command `fatxctl resize X:` does the same. Do not plug the disk into a console before this.
- **Disk Management and `diskpart`** (*Extend Volume*, *Shrink Volume*, `extend`, `shrink`) also work, on a volume that is alone in its partition. Windows changes the partition, then the scheduled task `FATX for Windows\Resume` adapts the volume, as soon as all its files are closed; the volume disappears for a moment while the data moves. Until then it keeps its old size, and its files can be used; if the disk is unplugged before that, it comes back read-only until the task has run. Shrinking moves files first, and can take a while. Windows only offers this for NTFS and ReFS, so the driver gives the name NTFS to the two Windows services that do this work, never to other programs and never under BitLocker.
- **VeraCrypt**: extend the volume with VeraCrypt Expander, then run `fatxctl resize X:`. It cannot be shrunk: VeraCrypt Expander refuses.
- **BitLocker**: a volume unlocked by BitLocker can be shrunk, not extended. BitLocker has to encrypt the added space, and may suspend its protection meanwhile. What happens if the power is cut at that moment is not fully tested yet, so extending is turned off. The command therefore refuses, also when another tool extended the partition, or while BitLocker is still encrypting. To get a larger volume: copy the files elsewhere, create and encrypt a larger partition, format it as FATX, then copy the files back.
- **Not possible**: volumes of a console disk, whose size is set by the console, and dynamic disks.

**Partition resized by another tool.** Nothing in the volume records its size. If a partition tool changes the size without adapting the volume, the driver finds the real root folder and mounts the volume read-only: the files stay readable, except what lies after the end of a partition that was shrunk. Nothing is written, `chkdsk` and `fatxctl repair` refuse to repair and give the reason, and the volume is not reported as damaged. If the partition was extended, `fatxctl resize X:` adapts the volume, except under BitLocker. If it was shrunk, give the partition its original size back first, or copy the files and format it again.

## Encrypted volumes
FATX works inside a volume unlocked by BitLocker or by another encryption program. The driver decrypts nothing and never writes on a disk that is still locked. Tested with VeraCrypt 1.26.31, container in a file and whole partition: format, read, write, check, repair window of Windows, defragmentation, TRIM, unmount, forced unmount with open files. Tested with BitLocker: format, volume filled up, locked, unlocked and read again, check, repair, optimization.

- **Optimization**: `fatxctl optimize`, `defrag` and `trim` work when you start them. A volume in a file does not tell its type of disk: use `fatxctl defrag`. The scheduled task leaves such a volume alone unless VeraCrypt allows it (*Allow Windows Disk Defragmenter to defragment non-system partition/drive*), as Windows does for NTFS.
- **Hidden volume**: writing, defragmentation and TRIM on the outer volume can destroy it, whatever the file system.
- **TRIM**: VeraCrypt passes it on only for an encrypted partition or disk, with its option *Allow TRIM command for non-system SSD partition/drive*. Without the option it accepts the command and does nothing, and `fatxctl` says so.
- **Unplugging**: the volume stays valid. A write that Windows keeps in memory is lost if the disk is removed before it is made, as on NTFS. Windows then shows its "delayed write failed" message, and the driver returns an error to the next program that flushes a file of this volume, and to every write while the disk is missing. With its default settings, VeraCrypt does not pass on the order to empty the cache of the disk itself: so a power loss can also lose what the disk itself had not written yet. Since version 1.26.30, bit 0x2000 of the value `VeraCryptConfig` (`HKLM\SYSTEM\CurrentControlSet\Services\veracrypt`) makes it pass the order on. Unplugging is tested with this setting, a power loss is not. Dismount the volume before you unplug the disk.
- **VeraCrypt hidden volume**: writing to the outer volume can destroy the hidden one, with any file system, and no driver can see it. Mount the outer volume with the VeraCrypt option *Protect hidden volume against damage caused by writing to outer volume* (*Mount Options*). Not tested with FATX.
- **BitLocker**: two ways, see *BitLocker* below.

## BitLocker
**Volume that already has files.** Back up the files first: this is new, and see the limits below. In an administrator command prompt:

```bat
fatxctl bitlocker X:
manage-bde -status X:
```

It asks for a password, and shows a recovery key: **write it down**. The options of `manage-bde -on` can follow, and then replace this choice, for example `fatxctl bitlocker X: -pw -rp -used` to encrypt only the used space, which is quicker but leaves deleted data readable on the disk. The volume can be used while BitLocker encrypts it. Windows only encrypts its own file systems, so for a few seconds `fatxctl` puts in the first sector of the volume one that looks like NTFS, then puts the real one back. If the computer stops in between, the driver puts it back at the next mount.

**Turn BitLocker off**: `manage-bde -off X:`, or the BitLocker window of Windows. Leave at least 12 MB free.

**New volume.** You can also encrypt an ordinary empty partition, then format the unlocked volume as FATX.

**Limits**
- A console cannot read an encrypted disk. A console disk without a partition table and an image cannot be encrypted: `fatxctl` refuses.
- Explorer and `manage-bde -on` alone still refuse to turn BitLocker on: use `fatxctl`.
- Turning BitLocker off on a full volume is refused by Windows: it needs room for its files. Refused with 1 MB free, accepted with 2 MB. The files are untouched and the volume stays encrypted: free some space and try again.
- Once decrypted, a FATX volume is no longer in the BitLocker list of Windows. This is normal.
- Do not open the volume with an older version of this driver: it would mount it read-only.
- If the computer stops while the first sector is replaced, and the disk is then plugged into a computer without this driver, Windows may offer to format it. **Refuse**, and plug it into a computer that has the driver.
- During the encryption, a program that writes directly to the first sector of the volume can make BitLocker stop.
- BitLocker keeps areas inside the volume (about 200 KB, or more than 5 MB with BitLocker To Go, used for USB keys) and discards what is written there. They are in its own files, `FVE2.{...}` in `System Volume Information`, or marked as bad clusters by formatting. A volume that does not avoid them, for example one copied from a disk image, is mounted read-only. Repair marks these areas if they are free. If files already use them, that data is lost: repair names the files, writes nothing, and asks you to copy the files and format again.
- If the driver cannot read the disk under a volume where BitLocker may be active, it mounts the volume read-only.

**Tested** on Windows Server 2022 and 2025 (GitHub machines), with virtual disks of 256 MB to 3 GB, FATX and XTAF, clusters of 4 to 64 KB, 512-byte sectors (also 4096 on Server 2022), full and used-space encryption:
- BitLocker turned on, volume locked, unlocked, and BitLocker turned off, more than 60 times in a row on each system, with files written and deleted meanwhile: no file changed.
- Virtual disk detached during the encryption and the decryption: both go on when it is back. This is not a power loss: detaching empties the cache of the disk first.
- Power loss, in a virtual machine with Windows Server 2022: more than 400 cuts at any time during the encryption and the decryption, half of the tests also losing part of what the disk had not written yet. After the restart, every file was read again: none had changed. Up to 1 MB can stay marked as used after a cut: `chkdsk` or `fatxctl repair X:` gives it back. A file being written at the time of the cut can be incomplete, as on any volume.

**Not tested**: Windows 10 and 11, turning BitLocker To Go on for a volume that already has files, power loss on Windows Server 2025, large volumes, and a real disk.

## Return codes of fatxctl
`fatxctl` never asks a question. `optimize`, `trim` and `defrag` return: 0 done, 1 failure, 2 wrong syntax, 3 unknown disk type, 4 an optimization is already running on this disk. Volumes whose disk Windows does not give (images, encrypted volumes) are optimized one at a time. `maintain` leaves a busy disk for later and returns 0. `resize` returns: 0 done, 1 failure or volume in use, 2 wrong syntax, 3 this size or this volume is not possible, 4 an optimization or a resize is already running on this disk. `check` and `repair` return: 0 healthy, 1 repaired, 2 harmless problems, 3 serious problems or check impossible.

## Known bugs and limits
This list is kept up to date. Please report a bug that is not in it with an issue.

**Not tried yet**: Windows 10 and 11, a real console, a real console disk, a real USB key, a disk really unplugged or a real power cut during a resize (tried: program stopped, virtual disk detached, simulated power cuts). All tests were made on Windows Server 2022 and 2025 virtual machines, and with a fake kernel. So it is not proved that a console tolerates the file `fatxfsd.jnl` that the driver keeps in the root folder.

**Known bugs**
- Power cut during the very first creation of `fatxfsd.jnl`, then a write by a console before the disk comes back to Windows: up to 16 clusters can stay lost. No file is touched, and `fatxctl repair` puts them in `FOUND.000`.
- A card put into a card reader that is already plugged in is only seen after `fatxctl rescan`.
- Card swapped for a copy of itself: the driver compares its journal, the allocation table and the folders it has in memory before it writes again, so a copy used elsewhere is recognized. A copy whose only difference is in a folder page changed during the last second can still be taken for the same card. Only simulated, never tried on a real card reader.
- Partition shrunk by another tool: if all the files are in the part of the table that was removed, the volume looks empty; if the only file concerned lies entirely after the end, the volume is mounted for writing. Repair refuses in the second case.
- Random writes without cache, 32 at once: 7 to 36 % slower than on NTFS, FAT32 and exFAT, more so on a fast disk. The cause was not found.
- Quick removal, many small files: slower to create (23 to 36 %) and to delete (22 to 43 %) than on NTFS and exFAT, from 6 % slower to 18 % faster than on FAT32.
- Internal disk, many small files: faster than on NTFS, but slower to create than on FAT32 (16 to 28 %) and to delete than on FAT32 and exFAT (20 to 33 %).
- Many small files read for the first time, Windows Server 2025: at the same level in one measurement, up to 82 % slower than on NTFS and exFAT in another (FAT32 was slow there too). The cause was not looked for yet.

**Limits of the FATX format**: they come from the console, no driver can lift them.
- Files up to 4 GB, 4096 entries in a folder, names up to 42 characters, unaccented letters, digits and usual punctuation only.
- Dates to the nearest two seconds, from 2000 to 2127 (Xbox) or from 1980 to 2107 (Xbox 360).
- No volume label, access rights, compression, encryption of single files, alternate streams or hard links.
- The volumes of a console disk cannot be resized: the console sets their size.

**Limits on Windows**
- Windows 10 and 11 x64 only. No page file or hibernation file on FATX, and nothing in safe mode.
- A console disk has no partition table: Disk Management may offer to initialize it. **Refuse**, or it writes on the disk.
- Programs that only accept NTFS refuse FATX. So does Windows' `defrag`, until the next version of VolFormat (see *Commands*): use `fatxctl`.
- Disk Management and `diskpart` cannot resize a FATX volume under BitLocker, a VeraCrypt volume or a console disk. A VeraCrypt volume can be extended with its own tool, not shrunk; a BitLocker volume can be shrunk with `fatxctl resize`, not extended. See *Resizing a volume*.
- BitLocker: turned on with `fatxctl bitlocker`, not from Explorer; not for console disks; a full volume cannot be decrypted. See *BitLocker*.
- VeraCrypt: hidden volume and power cut not tried. See *Encrypted volumes*.
- Installation, update and uninstallation are done by hand. After an uninstallation, restart before you install again.

## Contributing
This project is open source. You can reuse it, modify it and share it. If possible, propose your changes here, with an issue or a pull request, so that everyone benefits.

## Credits
This driver exists because of the work of others:

- **Microsoft**: the [fastfat sample](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/fastfat-file-system-driver/), on which `fatxfsd.sys` is built ([MS-PL license](driver/fsd/LICENSE-MS-PL.txt), copyright notices kept).
- **[Free60](https://free60.org/System-Software/Systems/FATX/)** and **[XboxDevWiki](https://xboxdevwiki.net/FATX)**, and everyone who wrote there: the description of the format and the location of the partitions.
- **Matt Borgerson and the contributors of [libfatx](https://github.com/XboxDev/fatx)** (GPL-2.0), and the contributors of **[FATX Bridge](https://github.com/Lomzlomz/fatx-bridge)** (MIT): read to understand the format. No code was copied.
- **[Eaton Works](https://fatxplorer.eaton-works.com/fatx-file-system-limitations-reference/)**, author of FATXplorer: the reference of the limits of FATX.
- **[VolFormat](https://github.com/Alfly-Alyx/VolFormat)**: its SDK, for formatting and for `chkdsk`.

## License
Two licenses, neither needs permission to reuse the code:

| Files | License |
|---|---|
| Everything not listed below: `core/`, `driver/vol/`, `driver/journal/`, `driver/tasks/`, `driver/*.sh`, `driver/fatx.reg`, `driver/fmt/volformat.reg`, `tools/`, `tests/`, the scripts, and in `driver/fsd/` the files `fatxjrnl.c`, `fatxlink.c`, `fatxmem.c`, `fatxmeta.c`, `fatxsup.c`, `fatxsup.h` and `fatxtrim.c` | [MIT](LICENSE) |
| `driver/fsd/`, all other files: Microsoft's fastfat sample and its modifications for FATX | [MS-PL](driver/fsd/LICENSE-MS-PL.txt) |
| `driver/fmt/volume.c`, `volume.h`, `volfmt.h` and `volchk.h`: taken from VolFormat | [MIT, VolFormat](driver/fmt/LICENSE-VolFormat-sdk.txt) |

`fatxfsd.sys` contains code under both MS-PL and MIT.
