/* TESTDRV.C - verifie que CLEVERDRV tient bien.
 *
 * Ce programme cree un seul fichier, TESTDRV.TMP, sur le lecteur courant,
 * et l'efface a la fin. Il ne modifie aucun fichier existant.
 *
 * Chaque secteur ecrit porte son numero et le nombre de fois qu'on l'a
 * ecrit : un secteur perime ou venu d'ailleurs se voit tout de suite.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <fcntl.h>
#include <io.h>
#include <direct.h>
#include <sys\types.h>
#include <sys\stat.h>
#include "DC.H"

#define TEST_FILE       "TESTDRV.TMP"
#define FILE_SECTORS    600     /* 300 Ko */
#define SMALL_SECTORS   100     /* pour les verrous : tient dans 256 Ko */
#define SECTOR_WORDS    256
#define MAX_TRANSFER    48      /* secteurs par lecture ou ecriture */

static Word versions[FILE_SECTORS];
static Word transfer[MAX_TRANSFER * SECTOR_WORDS];
static Word control[SECTOR_WORDS];

static char path[80];
static int  file;
static int  failures;

static Long fileSector[SMALL_SECTORS];  /* leur place sur le lecteur */
static Word foundSectors;


static void result(char *name, int ok)
{
    printf("%-52s %s\n", name, ok ? "OK" : "ECHEC");
    if (!ok)
        failures++;
}

static void stop(char *message)
{
    printf("%s\n", message);
    exit(1);
}

/* ----- Le contenu du fichier de test ------------------------------------ */

static Word pattern(Word sector, Word position)
{
    return (sector + versions[sector] * 1031) ^ (position * 257);
}

static int checkSector(Word *data, Word sector)
{
    Word i;

    for (i = 0; i < SECTOR_WORDS; i++)
        if (data[i] != pattern(sector, i))
            return 0;
    return 1;
}

static int seekSector(Word sector)
{
    return lseek(file, (Long)sector * 512, SEEK_SET) != -1L;
}

static int writeSectors(Word sector, Word count)
{
    Word i, j;

    for (i = 0; i < count; i++) {
        versions[sector + i]++;
        for (j = 0; j < SECTOR_WORDS; j++)
            transfer[i * SECTOR_WORDS + j] = pattern(sector + i, j);
    }
    return seekSector(sector)
           && write(file, (char *)transfer, count * 512) == (int)(count * 512);
}

static int readAndCheck(Word sector, Word count)
{
    Word i;

    memset(transfer, 0, count * 512);
    if (!seekSector(sector)
        || read(file, (char *)transfer, count * 512) != (int)(count * 512))
        return 0;
    for (i = 0; i < count; i++)
        if (!checkSector(transfer + i * SECTOR_WORDS, sector + i))
            return 0;
    return 1;
}

static int createFile(Word sectors)
{
    Word sector, count;

    file = open(path, O_BINARY | O_RDWR | O_CREAT | O_TRUNC,
                S_IREAD | S_IWRITE);
    if (file < 0)
        return 0;
    for (sector = 0; sector < sectors; sector += count) {
        count = MAX_TRANSFER;
        if (count > sectors - sector)
            count = sectors - sector;
        if (!writeSectors(sector, count))
            return 0;
    }
    return 1;
}

/* ----- Les tests -------------------------------------------------------- */

/* Chaque place est soit dans la file, soit verrouillee, et deux blocs du
 * cache ne viennent jamais du meme endroit du disque. */
static int tablesAreSound(void)
{
    int i;

    if (!readCache() || queueLength + lockedCount != slotCount)
        return 0;
    for (i = 1; i < blockCount; i++)
        if (blocks[i].number == blocks[i - 1].number)
            return 0;
    return 1;
}

static int randomAccess(int operations)
{
    Word sector, count;
    int i;

    for (i = 0; i < operations; i++) {
        count = 1 + rand() % ((rand() & 3) ? 6 : MAX_TRANSFER);
        sector = rand() % (FILE_SECTORS - count + 1);
        if (rand() % 3 == 0) {
            if (!writeSectors(sector, count))
                return 0;
        } else if (!readAndCheck(sector, count))
            return 0;
    }
    return 1;
}

/* Le tampon transfer recoit la version du cache, control celle du disque. */
static int sameOnDisk(Volume *volume, Long sector)
{
    return readSectors(volume, 1, sector, 1, transfer)
           && readSectors(volume, 0, sector, 1, control)
           && memcmp(transfer, control, 512) == 0;
}

/* Compare au disque tout ce que le cache contient de ce lecteur. */
static int compareWithDisk(Volume *volume, Long *compared)
{
    Block *block;
    Long sector, misses;
    int place;

    if (!readCache())
        return 0;
    misses = fromDisk;
    for (block = blocks; block < blocks + blockCount; block++) {
        if ((int)(block->number >> 22) != volume->disk)
            continue;
        for (place = 0; place < BLOCK_SECTORS; place++) {
            if ((block->valid & 1 << place) == 0)
                continue;
            sector = blockSector(block, volume->disk, place);
            if (sector < volume->firstSector
                || sector - volume->firstSector >= volume->sectorCount)
                continue;               /* hors de ce lecteur */
            if (!sameOnDisk(volume, sector - volume->firstSector))
                return 0;
            (*compared)++;
        }
    }
    readCache();
    return fromDisk == misses;          /* tout devait venir du cache */
}

static void compareEverything(void)
{
    Volume volume;
    Long compared;
    int drive, ok;
    char text[60];

    compared = 0;
    ok = 1;
    for (drive = 2; drive < 26; drive++) {
        if (openVolume(&volume, drive) == 0)
            ok &= compareWithDisk(&volume, &compared);
        closeVolume(&volume);
    }
    sprintf(text, "Cache identique au disque (%lu secteurs)", compared);
    result(text, ok && compared > 0);
}

/* Appelee par visitFiles : note ou se trouve le fichier de test. */
static void locateFile(Volume *volume, File *found)
{
    Word cluster, i;

    for (cluster = found->firstCluster; cluster;
         cluster = nextCluster(volume, cluster))
        for (i = 0; i < volume->sectorsPerCluster; i++)
            if (foundSectors < SMALL_SECTORS)
                fileSector[foundSectors++] = clusterSector(volume, cluster) + i;
}

static Long numberOf(Volume *volume, Word sector, Word *bit)
{
    return blockNumber(volume->disk,
                       volume->firstSector + fileSector[sector], bit);
}

static int lockFile(Volume *volume)
{
    Word sector, bit;

    for (sector = 0; sector < SMALL_SECTORS; sector++)
        if (!readSectors(volume, 1, fileSector[sector], 1, transfer)
            || !lockBlock(numberOf(volume, sector, &bit)))
            return 0;
    return 1;
}

static int isFileLocked(Volume *volume)
{
    Word sector, bit;
    Block *block;

    readCache();
    for (sector = 0; sector < SMALL_SECTORS; sector++) {
        block = findBlock(numberOf(volume, sector, &bit));
        if (block == 0 || !block->locked || (block->valid & bit) == 0)
            return 0;
    }
    return 1;
}

static int isFileOnDisk(Volume *volume)
{
    Word sector;

    for (sector = 0; sector < SMALL_SECTORS; sector++)
        if (!readSectors(volume, 0, fileSector[sector], 1, control)
            || !checkSector(control, sector))
            return 0;
    return 1;
}

static int discardFile(Volume *volume)
{
    Word sector, bit;

    for (sector = 0; sector < SMALL_SECTORS; sector++)
        discardBlock(numberOf(volume, sector, &bit));
    readCache();
    for (sector = 0; sector < SMALL_SECTORS; sector++)
        if (findBlock(numberOf(volume, sector, &bit)))
            return 0;
    return 1;
}

/* Lit plus que le cache ne peut contenir. Il ne doit alors rester, hors
 * verrous, que ce qu'on vient de lire. */
static int replaceEverything(Volume *volume, Long length)
{
    Long sector, first, last;
    Word bit;
    Block *block;

    for (sector = 0; sector < length; sector += MAX_TRANSFER)
        if (!readSectors(volume, 1, sector, MAX_TRANSFER, transfer))
            return 0;

    readCache();
    first = blockNumber(volume->disk, volume->firstSector, &bit);
    last = blockNumber(volume->disk, volume->firstSector + sector - 1, &bit);
    for (block = blocks; block < blocks + blockCount; block++)
        if (!block->locked && (block->number < first || block->number > last))
            return 0;
    return blockCount == slotCount;
}

static void testLocks(void)
{
    Volume volume;
    char *problem;
    Long length;
    int locksBefore, ok;

    ok = createFile(SMALL_SECTORS);
    close(file);
    problem = openVolume(&volume, path[0] - 'A');
    if (problem)
        stop(problem);
    foundSectors = 0;
    if (!ok || !visitFiles(&volume, path, locateFile)
        || foundSectors < SMALL_SECTORS)
        stop("Impossible de retrouver le fichier de test.");

    readCache();
    locksBefore = lockedCount;
    result("Ecriture immediate sur le disque", isFileOnDisk(&volume));
    result("Verrouillage", lockFile(&volume) && isFileLocked(&volume));

    length = (Long)(slotCount + 1) * BLOCK_SECTORS;
    if (length + MAX_TRANSFER > volume.sectorCount)
        printf("Lecteur trop petit : remplacement non test\202.\n");
    else {
        result("Remplacement des plus anciens",
               replaceEverything(&volume, length));
        result("Les blocs verrouilles sont restes", isFileLocked(&volume));
    }

    file = open(path, O_BINARY | O_RDWR);
    ok = readAndCheck(0, MAX_TRANSFER);
    ok &= writeSectors(0, MAX_TRANSFER);
    ok &= writeSectors(MAX_TRANSFER, MAX_TRANSFER);
    ok &= readAndCheck(MAX_TRANSFER / 2, MAX_TRANSFER);
    close(file);
    result("Reecriture d'un fichier verrouille",
           ok && isFileOnDisk(&volume) && isFileLocked(&volume));
    result("Retrait du cache", discardFile(&volume)
                               && lockedCount == locksBefore);
    closeVolume(&volume);
}

int main(int argc, char **argv)
{
    int operations;

    operations = (argc > 1) ? atoi(argv[1]) : 3000;
    if (operations <= 0) {
        printf("Verifie le bon fonctionnement de CLEVERDRV.\n\n"
               "TESTDRV [n]   n : lectures et ecritures au hasard,"
               " 3000 par defaut\n");
        return 1;
    }
    if (!openCache())
        stop("CLEVERDRV n'est pas install\202.");
    if (!trueName(TEST_FILE, path) || path[1] != ':')
        stop("Lecteur incorrect.");
    if (access(path, 0) == 0)
        stop("TESTDRV.TMP existe deja : effacez-le d'abord.");

    result("Tables du cache", tablesAreSound());

    if (!createFile(FILE_SECTORS)) {
        close(file);
        remove(path);
        stop("Il faut 300 Ko libres sur ce lecteur.");
    }
    result("Lectures et ecritures au hasard", randomAccess(operations));
    close(file);

    testLocks();
    remove(path);
    compareEverything();
    result("Tables du cache, a la fin", tablesAreSound());

    printf("\n%s\n", failures ? "CLEVERDRV a un probleme : ne vous en servez"
                                " pas." : "Tout va bien.");
    return failures ? 1 : 0;
}
