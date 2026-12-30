/* FAT.C - retrouve les fichiers d'un disque FAT12 ou FAT16.
 *
 * On lit la FAT et les repertoires en demandant a CLEVERDRV de se taire :
 * sinon, ces lectures rempliraient le cache qu'on observe.
 */

#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include "DC.H"

#define FAT_CHUNK       16384   /* octets */
#define READ_COMMAND    4
#define READ_ERROR      0x8000
#define BIG_SECTORS     0x0002  /* pilote : numeros de secteur 32 bits */

#define VOLUME_LABEL    0x08    /* attributs d'une entree de repertoire */
#define DIRECTORY       0x10
#define DELETED         0xE5

typedef struct {                /* requete de lecture d'un pilote DOS */
    Byte length;
    Byte unit;
    Byte command;
    Word status;
    Byte reserved[8];
    Byte media;
    void *buffer;
    Word count;
    Word sector;                /* FFFF : voir bigSector */
    void *volumeId;
    Long bigSector;
} Request;

typedef struct {                /* une entree de repertoire */
    Byte name[11];
    Byte attribute;
    Byte reserved[10];
    Word time, date;
    Word firstCluster;
    Long size;
} Entry;


int readSectors(Volume *volume, int throughCache, Long sector,
                Word count, void *buffer)
{
    Request request;
    Word status;

    memset(&request, 0, sizeof(request));
    request.length = sizeof(request);
    request.unit = (Byte)volume->unit;
    request.command = READ_COMMAND;
    request.media = (Byte)volume->media;
    request.buffer = buffer;
    request.count = count;
    request.sector = (Word)sector;
    if (*(Word *)((Byte *)volume->driver + 4) & BIG_SECTORS) {
        request.sector = 0xFFFF;
        request.bigSector = sector;
    }

    if (!throughCache)
        setBypass(1);
    status = callDriver(volume->driver, &request);
    if (!throughCache)
        setBypass(0);
    return (status & READ_ERROR) == 0;
}

static char *readFat(Volume *volume)
{
    Word chunkSectors, chunks, i, count;
    Long sector, end;

    chunkSectors = FAT_CHUNK / volume->sectorSize;
    chunks = (volume->sectorsPerFat + chunkSectors - 1) / chunkSectors;
    volume->fat = calloc(chunks + 1, sizeof(Byte *));
    if (volume->fat == 0)
        return "M\202moire insuffisante.";

    sector = volume->fatStart;
    end = sector + volume->sectorsPerFat;
    for (i = 0; i < chunks; i++) {
        volume->fat[i] = malloc(FAT_CHUNK);
        if (volume->fat[i] == 0)
            return "M\202moire insuffisante.";
        count = chunkSectors;
        if (sector + count > end)
            count = (Word)(end - sector);
        if (!readSectors(volume, 0, sector, count, volume->fat[i]))
            return "Erreur de lecture du disque.";
        sector += count;
    }
    return 0;
}

/* Cherche le DPB (Drive Parameter Block) d'un lecteur dans la liste de DOS. */
static Byte *findDpb(int drive)
{
    Byte *dpb;

    dpb = *(Byte **)listOfLists();
    while (FP_OFF(dpb) != 0xFFFF) {
        if (dpb[0] == (Byte)drive)
            return dpb;
        dpb = *(Byte **)(dpb + 0x19);
    }
    return 0;
}

/* Le BDS (Block Device Structure) d'IO.SYS dit sur quel disque physique se
 * trouve un lecteur, et ou sa partition commence. */
static Byte *findBds(int drive)
{
    Byte *bds;

    for (bds = firstBds(); FP_OFF(bds) != 0xFFFF; bds = *(Byte **)bds)
        if (bds[0x05] == (Byte)drive)
            return bds;
    return 0;
}

char *openVolume(Volume *volume, int drive)
{
    Byte *dpb, *bds;

    memset(volume, 0, sizeof(*volume));
    volume->drive = drive;
    dpb = findDpb(drive);
    bds = findBds(drive);
    if (dpb == 0 || bds == 0 || !isCachedDisk(bds[0x04])
        || FP_SEG(*(void **)(dpb + 0x13)) != FP_SEG(bds)
        || *(Word *)(dpb + 0x02) != 512)
        return "CLEVERDRV ne s'occupe pas de ce lecteur.";

    volume->disk = bds[0x04] - 0x80;
    volume->firstSector = *(Long *)(bds + 0x17);
    volume->unit = dpb[0x01];
    volume->sectorSize = *(Word *)(dpb + 0x02);
    volume->sectorsPerCluster = dpb[0x04] + 1;
    volume->fatStart = *(Word *)(dpb + 0x06);
    volume->dataStart = *(Word *)(dpb + 0x0B);
    volume->lastCluster = *(Word *)(dpb + 0x0D) - 1;
    volume->sectorsPerFat = *(Word *)(dpb + 0x0F);
    volume->rootStart = *(Word *)(dpb + 0x11);
    volume->driver = *(void **)(dpb + 0x13);
    volume->media = dpb[0x17];
    volume->sectorCount = clusterSector(volume, volume->lastCluster)
                          + volume->sectorsPerCluster;
    return readFat(volume);
}

void closeVolume(Volume *volume)
{
    Byte **chunk;

    if (volume->fat == 0)
        return;
    for (chunk = volume->fat; *chunk; chunk++)
        free(*chunk);
    free(volume->fat);
    volume->fat = 0;
}

static Word fatByte(Volume *volume, Long offset)
{
    return volume->fat[(int)(offset / FAT_CHUNK)][(Word)(offset % FAT_CHUNK)];
}

Word nextCluster(Volume *volume, Word cluster)
{
    Long offset;
    Word next;

    if (volume->lastCluster > 4085) {           /* FAT16 */
        offset = (Long)cluster * 2;
        next = fatByte(volume, offset) | fatByte(volume, offset + 1) << 8;
    } else {                                    /* FAT12 */
        offset = (Long)cluster * 3 / 2;
        next = fatByte(volume, offset) | fatByte(volume, offset + 1) << 8;
        next = (cluster & 1) ? next >> 4 : next & 0x0FFF;
    }
    return (next < 2 || next > volume->lastCluster) ? 0 : next;
}

Long clusterSector(Volume *volume, Word cluster)
{
    return volume->dataStart
           + (Long)(cluster - 2) * volume->sectorsPerCluster;
}

/* "COMMAND COM" -> "COMMAND.COM" */
static void copyName(char *to, Byte *name)
{
    int i;

    for (i = 0; i < 8 && name[i] != ' '; i++)
        *to++ = name[i];
    if (name[8] != ' ')
        *to++ = '.';
    for (i = 8; i < 11 && name[i] != ' '; i++)
        *to++ = name[i];
    *to = 0;
}

/* Un nom sans joker est-il conforme a un modele avec des ? */
static int matches(char *name, char *pattern)
{
    while (*pattern) {
        if (*pattern == *name || (*pattern == '?' && *name && *name != '.'))
            name++;
        else if (*pattern == '.' && *name == 0)
            ;                                   /* "LISEZMOI" et "*.*" */
        else if (*pattern != '?')
            return 0;
        pattern++;
    }
    return *name == 0;
}

static int visitDirectory(Volume *volume, char *path, Word cluster,
                          char *pattern, Visitor visit);

static int visitEntry(Volume *volume, char *path, Entry *entry,
                      char *pattern, Visitor visit)
{
    File file;
    int length;
    Word cluster;

    length = strlen(path);
    if (length + 14 > sizeof(file.path))
        return 1;
    strcpy(file.path, path);
    copyName(file.path + length, entry->name);
    file.firstCluster = entry->firstCluster;
    file.isDirectory = (entry->attribute & DIRECTORY) != 0;

    if (!file.isDirectory) {
        file.sectors = (entry->size + volume->sectorSize - 1)
                       / volume->sectorSize;
        if (pattern == 0 || (strncmp(pattern, path, length) == 0
                             && strchr(pattern + length, '\\') == 0
                             && matches(file.path + length,
                                        pattern + length)))
            visit(volume, &file);
        return 1;
    }

    strcat(file.path, "\\");
    if (pattern == 0) {
        file.sectors = 0;                       /* DOS la note 0 : on compte */
        for (cluster = file.firstCluster; cluster;
             cluster = nextCluster(volume, cluster))
            file.sectors += volume->sectorsPerCluster;
        visit(volume, &file);
    } else if (strncmp(pattern, file.path, strlen(file.path)) != 0)
        return 1;
    return visitDirectory(volume, file.path, file.firstCluster,
                          pattern, visit);
}

/* Parcourt un repertoire. cluster = 0 : la racine, qui a une place fixe. */
static int visitDirectory(Volume *volume, char *path, Word cluster,
                          char *pattern, Visitor visit)
{
    Entry *entries;
    Long sector;
    Word count, perRead, i;
    int ok, last;

    entries = malloc(volume->sectorsPerCluster * volume->sectorSize);
    if (entries == 0)
        return 0;

    sector = cluster ? clusterSector(volume, cluster) : volume->rootStart;
    count = volume->sectorsPerCluster;
    ok = 1;
    last = 0;
    while (!last) {
        if (cluster == 0 && sector + count > volume->dataStart)
            count = (Word)(volume->dataStart - sector);
        ok = readSectors(volume, 0, sector, count, entries);
        if (!ok)
            break;

        perRead = count * (volume->sectorSize / sizeof(Entry));
        for (i = 0; ok && i < perRead; i++) {
            if (entries[i].name[0] == 0) {
                last = 1;
                break;
            }
            if (entries[i].name[0] != DELETED && entries[i].name[0] != '.'
                && !(entries[i].attribute & VOLUME_LABEL))
                ok = visitEntry(volume, path, &entries[i], pattern, visit);
        }
        if (!ok)
            break;

        if (cluster) {
            cluster = nextCluster(volume, cluster);
            sector = clusterSector(volume, cluster);
            last |= (cluster == 0);
        } else {
            sector += count;
            last |= (sector >= volume->dataStart);
        }
    }
    free(entries);
    return ok;
}

int visitFiles(Volume *volume, char *pattern, Visitor visit)
{
    char root[4];

    strcpy(root, "A:\\");
    root[0] += (char)volume->drive;
    return visitDirectory(volume, root, 0, pattern, visit);
}
