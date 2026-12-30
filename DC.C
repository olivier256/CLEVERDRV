/* DC.C - montre les fichiers presents dans CLEVERDRV, en verrouille
 * (DC +FICHIER) ou en retire (DC -FICHIER).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include "DC.H"

#define ROOM_FOR_LINES  64      /* agrandissement du tableau de lignes */
#define NEVER           0xFFFF  /* age d'un fichier entierement verrouille */

typedef struct {
    char *name;
    Long cached;                /* secteurs en cache                   */
    Long total;                 /* secteurs du fichier, 0 : sans objet */
    Word age;                   /* du plus ancien bloc non verrouille  */
} Line;

static Line *lines;
static int lineCount;
static int lineRoom;

static int outOfMemory;
static int fileCount;           /* fichiers trouves pour un + ou un - */
static int locking;             /* 1 pour un +, 0 pour un -           */
static int readFailed;
static int cacheFull;


static void fail(char *message)
{
    printf("%s\n", message);
    exit(1);
}

static Long kilobytes(Long sectors)
{
    return (sectors + 1) / 2;
}

static Long numberOf(Volume *volume, Long sector, Word *bit)
{
    return blockNumber(volume->disk, volume->firstSector + sector, bit);
}

/* ----- La liste --------------------------------------------------------- */

static void startLine(Line *line, Long total)
{
    line->cached = 0;
    line->total = total;
    line->age = NEVER;
}

/* Compte les secteurs en cache et note a qui ils appartiennent. */
static void countSectors(Volume *volume, Long sector, Long count, Line *line)
{
    Block *block;
    Long number, lastNumber;
    Word bit;

    block = 0;
    lastNumber = 0xFFFFFFFFL;
    for (; count > 0; count--, sector++) {
        number = numberOf(volume, sector, &bit);
        if (number != lastNumber)
            block = findBlock(number);
        lastNumber = number;
        if (block && (block->valid & bit)) {
            block->named |= bit;
            line->cached++;
            if (!block->locked && block->age < line->age)
                line->age = block->age;
        }
    }
}

static void countFile(Volume *volume, File *file, Line *line)
{
    Word cluster;
    Long left, count;

    startLine(line, file->sectors);
    left = file->sectors;
    cluster = file->firstCluster;
    while (left > 0 && cluster) {
        count = volume->sectorsPerCluster;
        if (count > left)
            count = left;
        countSectors(volume, clusterSector(volume, cluster), count, line);
        left -= count;
        cluster = nextCluster(volume, cluster);
    }
}

static void addLine(Line *line, char *name)
{
    Line *bigger;

    if (line->cached == 0 || outOfMemory)
        return;
    if (lineCount == lineRoom) {
        lineRoom += ROOM_FOR_LINES;
        bigger = realloc(lines, lineRoom * sizeof(Line));
        if (bigger == 0) {
            outOfMemory = 1;
            return;
        }
        lines = bigger;
    }
    line->name = strdup(name);
    if (line->name == 0)
        outOfMemory = 1;
    else
        lines[lineCount++] = *line;
}

static void listFile(Volume *volume, File *file)
{
    Line line;

    countFile(volume, file, &line);
    addLine(&line, file->path);
}

/* Les zones du disque qui ne sont pas des fichiers */
static void listArea(Volume *volume, char *name, Long start, Long end)
{
    Line line;
    char text[40];

    startLine(&line, end - start);
    countSectors(volume, start, end - start, &line);
    sprintf(text, "%c: %s", volume->drive + 'A', name);
    addLine(&line, text);
}

/* Ce que personne n'a reclame : clusters libres, fins de clusters, table
 * des partitions... */
static void listLeftovers(void)
{
    Block *block;
    Line line;
    Word rest;

    startLine(&line, 0L);
    for (block = blocks; block < blocks + blockCount; block++) {
        rest = block->valid & ~block->named;
        if (rest && !block->locked && block->age < line.age)
            line.age = block->age;
        for (; rest; rest &= rest - 1)
            line.cached++;
    }
    addLine(&line, "(espace libre)");
}

/* Un disque dont rien n'est en cache n'a pas besoin d'etre parcouru. */
static int isUsed(Volume *volume)
{
    Long first, last;
    Word bit;
    Block *block;

    first = numberOf(volume, 0L, &bit);
    last = numberOf(volume, volume->sectorCount - 1, &bit);
    for (block = blocks; block < blocks + blockCount; block++)
        if (block->number >= first && block->number <= last)
            return 1;
    return 0;
}

static void listDrive(int drive)
{
    Volume volume;

    if (openVolume(&volume, drive) == 0 && isUsed(&volume)) {
        listArea(&volume, "(d\202marrage)", 0L, (Long)volume.fatStart);
        listArea(&volume, "(FAT)", (Long)volume.fatStart,
                 (Long)volume.rootStart);
        listArea(&volume, "(r\202pertoire racine)", (Long)volume.rootStart,
                 (Long)volume.dataStart);
        if (!visitFiles(&volume, 0, listFile))
            printf("%c: parcours incomplet.\n", drive + 'A');
    }
    closeVolume(&volume);
}

/* Le plus recent en haut, le prochain a partir en bas */
static int compareLines(const void *a, const void *b)
{
    const Line *x, *y;

    x = a;
    y = b;
    if (x->age != y->age)
        return x->age > y->age ? -1 : 1;
    return strcmp(x->name, y->name);
}

static void list(void)
{
    int drive, i;
    Line *line;
    Long reads;

    for (drive = 2; drive < 26; drive++)
        listDrive(drive);
    listLeftovers();
    if (outOfMemory)
        fail("M\202moire insuffisante.");
    qsort(lines, lineCount, sizeof(Line), compareLines);

    printf("En cache     Taille    %%      Sursis  Fichier\n");
    for (i = 0; i < lineCount; i++) {
        line = &lines[i];
        printf("%5lu Ko ", kilobytes(line->cached));
        if (line->total)
            printf("%7lu Ko %3lu%% ", kilobytes(line->total),
                   line->cached * 100 / line->total);
        else
            printf("%16s", "");
        if (line->age == NEVER)
            printf("verrouill\202");
        else
            printf("%8lu Ko", (Long)line->age * BLOCK_KB);
        printf("  %s\n", line->name);
    }

    printf("\n%u Ko occup\202s sur %u, dont %u verrouill\202s.\n",
           blockCount * BLOCK_KB, slotCount * BLOCK_KB,
           lockedCount * BLOCK_KB);
    reads = fromCache + fromDisk;
    if (reads)
        printf("%lu lectures, dont %lu%% sans acc\212s au disque.\n",
               reads, fromCache * 100 / reads);
}

/* ----- DC +FICHIER et DC -FICHIER --------------------------------------- */

/* Lit le bloc a travers le cache, puis le verrouille. */
static void lockSector(Volume *volume, Long sector, Long number)
{
    static Byte buffer[BLOCK_SECTORS * 512];
    Word bit, first, count;

    numberOf(volume, sector, &bit);
    for (first = 0; bit > 1; bit >>= 1)
        first++;
    count = BLOCK_SECTORS;              /* le bloc entier, sans deborder */
    if (sector < first) {
        count -= first - (Word)sector;
        first = (Word)sector;
    }
    sector -= first;
    if (sector + count > volume->sectorCount)
        count = (Word)(volume->sectorCount - sector);

    if (!readSectors(volume, 1, sector, count, buffer))
        readFailed = 1;
    else if (!lockBlock(number))
        cacheFull = 1;
}

static void changeFile(Volume *volume, File *file)
{
    Line line;
    Word cluster, bit, i;
    Long left, sector, number, lastNumber;

    fileCount++;
    /* Les verrous ne doivent pas etouffer le reste du cache */
    if (locking && (Long)lockedCount + file->sectors / BLOCK_SECTORS
                   > (Long)slotCount * 3 / 4) {
        cacheFull = 1;
        return;
    }

    left = file->sectors;
    lastNumber = 0xFFFFFFFFL;
    for (cluster = file->firstCluster; cluster && left;
         cluster = nextCluster(volume, cluster)) {
        sector = clusterSector(volume, cluster);
        for (i = 0; i < volume->sectorsPerCluster && left; i++, left--) {
            number = numberOf(volume, sector + i, &bit);
            if (number == lastNumber)
                continue;
            lastNumber = number;
            if (locking)
                lockSector(volume, sector + i, number);
            else
                discardBlock(number);
        }
    }

    readCache();
    countFile(volume, file, &line);
    printf("%c %s : %lu Ko sur %lu en cache\n", locking ? '+' : '-',
           file->path, kilobytes(line.cached), kilobytes(line.total));
}

static void nameFile(Volume *volume, File *file)
{
    Line line;

    countFile(volume, file, &line);
}

/* Quand un fichier verrouille est reecrit ou efface, ses anciens clusters
 * restent verrouilles pour rien : on les rend. */
static void unlockOrphans(Volume *volume)
{
    Block *block;
    Long first, last;
    Word bit;

    if (lockedCount == 0 || !visitFiles(volume, 0, nameFile))
        return;
    first = numberOf(volume, (Long)volume->dataStart, &bit);
    last = numberOf(volume, volume->sectorCount - 1, &bit);
    for (block = blocks; block < blocks + blockCount; block++)
        if (block->locked && block->named == 0
            && block->number >= first && block->number <= last)
            unlockBlock(block->number);
    readCache();
}

static int change(char *argument)
{
    static char path[128];
    struct find_t found;
    Volume volume;
    char *problem;

    locking = (argument[0] == '+');
    fileCount = 0;
    readFailed = 0;
    cacheFull = 0;

    if (!trueName(argument + 1, path) || path[1] != ':')
        problem = "chemin incorrect.";
    else if (_dos_findfirst(path, _A_HIDDEN | _A_SYSTEM | _A_RDONLY, &found))
        problem = "fichier introuvable.";
    else {
        problem = openVolume(&volume, path[0] - 'A');
        if (problem == 0) {
            readCache();
            unlockOrphans(&volume);
            if (!visitFiles(&volume, path, changeFile) || readFailed)
                problem = "erreur de lecture du disque.";
            else if (cacheFull)
                problem = "on ne peut verrouiller que les 3/4 du cache.";
            else if (fileCount == 0)
                problem = "fichier introuvable.";
        }
        closeVolume(&volume);
    }
    if (problem)
        printf("%s : %s\n", argument + 1, problem);
    return problem == 0;
}

static void usage(void)
{
    printf("Montre ou modifie le contenu de CLEVERDRV.\n\n"
           "DC              Liste les fichiers en cache\n"
           "DC +FICHIER...  Charge des fichiers et les verrouille\n"
           "DC -FICHIER...  Retire des fichiers du cache\n\n"
           "Sursis : ce qu'il faut lire de nouveau sur les disques avant\n"
           "que le fichier commence \205 quitter le cache.\n");
    exit(1);
}

int main(int argc, char **argv)
{
    int i, ok;

    for (i = 1; i < argc; i++)
        if ((argv[i][0] != '+' && argv[i][0] != '-') || argv[i][1] == 0)
            usage();

    if (!openCache())
        fail("CLEVERDRV n'est pas install\202.");
    if (!readCache())
        fail("M\202moire insuffisante.");

    if (argc == 1) {
        list();
        return 0;
    }
    ok = 1;
    for (i = 1; i < argc; i++)
        ok &= change(argv[i]);
    return ok ? 0 : 1;
}
