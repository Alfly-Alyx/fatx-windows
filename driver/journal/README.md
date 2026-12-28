**English** | [Français](README.fr.md)

# Event log

File: `C:\Windows\Logs\FATX\fatxfsd.log`, shared by `fatxfsd.sys` and `fatxvol.sys`. At 2 MB it becomes `fatxfsd.log.1`, which replaces the previous one.

Settings in `HKLM\SYSTEM\CurrentControlSet\Services\fatxfsd\Parameters`, read when the drivers load:

| Value | Type | Effect |
|---|---|---|
| `Journal` | DWORD | 0: nothing. 1: events (default). 2: also every request received, with file names. |
| `JournalFile` | SZ | Another file, as a kernel path, for example `\??\D:\driver.log`. If it cannot be opened, the usual file is used. |

Level 1 records: loading, disk and partitions found, drive letter, mount, removal requested or unplug, volume released, disk errors and deliberate stops. File contents are never recorded.

## After a freeze

The last line of the file gives the last step. Lines bypass the cache of Windows but are written by a separate thread: the very last ones can be missing. Before loading, mounting, searching for partitions and removal, the driver waits until the line is written (one second at most).

At level 2, every request has a "debut" (start) line and a "fin" (end) line with the same number. A "debut" without its "fin" is a request that did not complete. Reads and writes served directly by the cache of Windows (Fast I/O) are not recorded.

## After a blue screen

The last 64 KB of the log are also added to the dump file, even if they were not on the disk yet. In WinDbg: `.enumtag`, data `{5C9E1B70-3F0B-4C57-9E0A-0FA7C0DE0001}`. Otherwise, search the file for `FATXDRV-LOG-1`. The memory is circular: the dates show where it ends.

# Volume journal (`fatxfsd.jnl`)

Not to be confused with the event log: this one puts the volume back in order after an unplug, like `$LogFile` on NTFS. exFAT has none. Code: `core/fatx_journal.c` (format and recovery), `driver/fsd/fatxjrnl.c` (driver).

- An ordinary, hidden file of 8 KB in the root folder, created at the first mount with write access, or at the first write if the volume was only found by its place on the disk. The console sees it like any other file. Windows does not show it and refuses to open it while the volume is mounted.
- Before an operation, the driver notes there the areas of the table it touches, the files being extended or shortened, and the move in progress. The note is flushed to the disk before going on.
- At mount, if notes remain, the recovery frees the lost clusters, fits the chains to the size of the files and completes the move. An interrupted recovery starts again at the next mount.
- Difference with NTFS: it does not record contents to copy back, it says where to look. Decisions come from the real state of the disk. If the disk was used on a console in the meantime, an outdated journal cannot overwrite what the console wrote.

Limits:
- Only metadata is protected. A file being copied keeps its last recorded size, often 0.
- The recovery reads every folder and the table: its duration depends on the volume. It only runs after an interruption.
- Beyond 256 files being written at the same time, the next ones are not noted: a power cut can leave them with extra clusters.
- A power cut while the journal is being created, followed by use on a console, can leave a few lost clusters.
- A volume dismounted without being clean is no longer resumed with its files still open: they must be opened again.
- Never tried on a real console.

To do without it: `VolumeJournal` (DWORD) set to 0, in the same key as above. The driver then only keeps the strict order of writes.
