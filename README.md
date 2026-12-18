# Cubicle

A small text editor for the Nintendo GameCube, made for original hardware and
a standard controller.

## Controls

| Control | Editing | Menus and files |
| --- | --- | --- |
| D-pad / control stick | Choose a key | Choose an item |
| C-stick | Move the cursor | Jump 10 items |
| A | Press the key | Select |
| B | Backspace | Back; in files, up a folder |
| X | Space | In files: copy, cut, paste, new file, new folder, rename, delete |
| Y | Symbols / letters | Refresh |
| Z | Shift; press twice for Shift Lock | |
| L | End of line; again for its start | Back through visited folders |
| R | New line | Forward through visited folders |
| Start | Menu | In files: menu |

Cubicle starts in the file list: choose a file to open it. While editing, Start
or the **Menu** key on the on-screen keyboard offers Save, Save as, Close and
the aspect ratio. Close goes back to the file list, and offers to save unsaved
text first. There, Start offers a new document, the aspect ratio and Exit. When
typing a name, Start or R confirms it and the **Back** key cancels. The
console's Reset button exits without saving.

## Files

Cubicle finds drives in Slot A, Slot B, Serial Port 1 and Serial Port 2, plus
GC Loader and FlippyDrive. These include SD Gecko-style adapters, SD2SP2 and USB
Dolphin. SD adapters in both Slot A and Serial Port 1 cannot be used together:
remove the one in Slot A to use Serial Port 1. Cards can be FAT16, FAT32 or
exFAT. FlippyDrive's SD card and internal flash appear as two drives, and the
list shows its firmware version. The internal flash cannot create or rename
folders, or copy files over 1 MB within itself. On exFAT cards, folders more
than 10 levels deep cannot be used.

When you save, the new file is read back from the drive and checked before the
old one is removed.

Copies are read back from the drive and compared with the original (SHA-256)
before they get their final name. A copy that does not match is deleted. When you
cut and paste to another drive, the originals are deleted only after everything
has been copied and checked.

After swapping a card or drive, press Y in the file list to read it again. If
you save after swapping and the file there is not the one you opened, Cubicle
asks before replacing it. Never remove a card while it is being written.

If the power is cut during a save or move, a file can appear under two names,
for example once more with ~ added. Both names share the same space on the
card, so deleting either would destroy the other. Cubicle refuses to delete or
replace either one. Copy the file somewhere else if you need it, then repair
the card on a computer (chkdsk or fsck). This check does not work on
FlippyDrive.

Names ending in a dot or a space cannot be used, because the drive might find a
different item, so rename them on a computer.

Only plain text files can be opened, up to 4 MB. Windows line endings are kept.
Characters outside plain English text appear as boxes but are saved unchanged.

## Video

Cubicle uses the video mode set by your loader or console: 480i, 576i or 480p.
To use 480p, turn it on in Swiss first. Interlaced modes are filtered to reduce
flicker.

On a 16:9 TV, set **Aspect ratio** to 16:9 in the menu so that letters are not
stretched.

## Building

With Docker:

    ./build.sh

Or install devkitPPC and [libogc2](https://github.com/extremscorner/libogc2),
then run `make`. Both create `cubicle.dol`.

`make test` runs the tests on your computer and needs only a C compiler.

## License

GNU General Public License version 3. See [LICENSE](LICENSE).

The fonts are the public domain X11 "misc-fixed" fonts. The FlippyDrive driver
(`source/flippy.c` and `source/flippy.h`) is by Extrems, from
[Swiss](https://github.com/emukidid/swiss-gc), under version 2 or later of the
license.
