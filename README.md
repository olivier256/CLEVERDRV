# CLEVERDRV

A hard disk cache for MS-DOS, to use **instead of SMARTDRV**. It can show which files it holds, and lock files so that they never leave.

```
C:\>DC +D:\CODE\CODE.EXE
+ D:\CODE\CODE.EXE : 121 Ko sur 121 en cache

C:\>DC
En cache     Taille    %      Sursis  Fichier
  121 Ko     121 Ko 100% verrouillé  D:\CODE\CODE.EXE
   17 Ko      17 Ko 100%     1902 Ko  C:\DC.EXE
   24 Ko      24 Ko 100%     1756 Ko  C:\DOS\MODE.COM
```

## Requirements

- MS-DOS 6.22 (the only version tested), a 386 or better
- `HIMEM.SYS`
- SMARTDRV not loaded

On-screen messages are in French.

## Installation

Copy `CLEVERDR.COM` and `DC.EXE` to `C:\DOS`. DOS limits file names to 8 characters, so the file is `CLEVERDR.COM`, but typing `CLEVERDRV` works. In `AUTOEXEC.BAT`, replace the SMARTDRV line:

```
LH C:\DOS\CLEVERDRV
C:\DOS\DC +D:\CODE\CODE.EXE
```

## Usage

| Command | Effect |
|---|---|
| `CLEVERDRV` | Installs a 2 MB cache |
| `CLEVERDRV 4096` | Another size, from 256 to 8192 KB |
| `CLEVERDRV /U` | Removes it from memory |
| `DC` | Lists the files in the cache |
| `DC +FILE` | Loads a file and locks it |
| `DC -FILE` | Removes a file, locked or not |

`DC` accepts wildcards and several files at once. The `Sursis` column shows how much new data can be read before the file starts leaving the cache.

After rebuilding a locked program, run `DC +FILE` again: the new version is usually stored elsewhere on the disk. This also unlocks the old one.

## Testing

`TESTDRV` checks that the cache can be trusted. Run it after installing CLEVERDRV, **on a copy of your disk first**. It takes a minute or two.

```
C:\>TESTDRV
Tables du cache                                      OK
Lectures et ecritures au hasard                      OK
Ecriture immediate sur le disque                     OK
Verrouillage                                         OK
Remplacement des plus anciens                        OK
Les blocs verrouilles sont restes                    OK
Reecriture d'un fichier verrouille                   OK
Retrait du cache                                     OK
Cache identique au disque (3992 secteurs)            OK
Tables du cache, a la fin                            OK

Tout va bien.
```

It works on the current drive, needs 300 KB free, and only writes one temporary file, `TESTDRV.TMP`, which it deletes. `TESTDRV 10000` runs more random reads and writes (3000 by default). The exit code is 0 if everything passed.

It has been run under QEMU with caches of 256 KB, 512 KB, 2 MB and 8 MB. Starting Windows and real disk write errors have not been tested.

## Limits

- Writes go straight to the disk: CLEVERDRV never delays them.
- Floppy disks and CD-ROMs are not cached.
- Locked files can take up to three quarters of the cache.
- Everything leaves the cache, locks included, when Windows starts or when a program sends the disk an unusual command, such as formatting.
- A program that drives the disk controller directly, without `INT 13h`, would go unnoticed.

| Cache | Memory below 1 MB |
|---|---|
| 256 KB | 14 KB |
| 2 MB | 23 KB |
| 8 MB | 53 KB |

## Building

With Microsoft C 6.0 and MASM 6.0, in the source directory: `NMAKE`, or `NMK`, which leaves more memory for the compiler. Object files go to `OBJ`.

| File | Contents |
|---|---|
| `CACHE.C` | The cache itself: what to keep, what to drop |
| `CLEVERDR.ASM` | Resident part: interrupts, stack, copies to extended memory |
| `INSTALL.ASM` | Installation and removal, not kept in memory |
| `DC.C` | The `DC` command |
| `TESTDRV.C` | The test program |
| `RESIDENT.C` | Reads the resident part's tables |
| `FAT.C` | Finds which sectors belong to which file |
| `LOWLEVEL.ASM` | Interrupts used by `DC` and `TESTDRV` |

## How it works

DOS reads and writes hard disks through `INT 13h`. CLEVERDRV intercepts these calls and keeps the data in extended memory, in blocks of 2 KB aligned on disk clusters. A block therefore belongs to a single file.

Each block has an entry of 10 bytes in memory: its *tag* (where it comes from on the disk) and its place in a queue, from the oldest to the most recent. A new block replaces the oldest one. Locking a block takes it out of the queue.

When a small read is not in the cache, CLEVERDRV reads the 8 KB around it, because what follows is often needed next.
