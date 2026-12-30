/* RESIDENT.C - lit les tables de CLEVERDRV, reste en memoire. */

#include <stdlib.h>
#include <dos.h>
#include "DC.H"

#define MAX_DRIVES      4
#define END             0       /* bout de la file */

#define NUMBER_BITS     0x00FF  /* tagHigh : voir CACHE.C */
#define VALID_SHIFT     8
#define VALID_BITS      0x0F
#define LOCKED          0x1000

/* Les memes structures que dans CACHE.C. La-bas, les pointeurs n'ont que
 * 16 bits : ici, ce sont des distances depuis le debut de son segment. */
typedef struct {
    Word tagLow, tagHigh;
    Word newer, older, next;
} Entry;

typedef struct {
    Word sectorsPerTrack, sectorsPerCylinder, shift;
} Drive;

typedef struct {
    Word  entryCount;
    Word  entries;
    Word  oldest, newest;
    Word  lockedCount;
    Long  fromCache, fromDisk;
    Drive drives[MAX_DRIVES];
} Cache;

Block *blocks;
int  blockCount, lockedCount, slotCount;
int  queueLength;
Long fromCache, fromDisk;

static Cache *cache;
static Byte *segment;

int openCache(void)
{
    cache = residentCache();
    if (cache == 0)
        return 0;
    segment = (Byte *)cache - FP_OFF(cache);
    slotCount = cache->entryCount;
    return 1;
}

int isCachedDisk(int disk)
{
    disk -= 0x80;
    return disk >= 0 && disk < MAX_DRIVES
           && cache->drives[disk].sectorsPerTrack != 0;
}

Long blockNumber(int disk, Long sector, Word *bit)
{
    sector += cache->drives[disk].shift;
    *bit = 1 << (int)(sector % BLOCK_SECTORS);
    return sector / BLOCK_SECTORS | (Long)disk << 22;
}

/* L'inverse : le secteur absolu d'une des quatre places d'un bloc. */
Long blockSector(Block *block, int disk, int place)
{
    return (block->number & 0x3FFFFFL) * BLOCK_SECTORS + place
           - cache->drives[disk].shift;
}

static void addBlock(Entry *entry, Word age, int locked)
{
    Block *block;

    block = &blocks[blockCount++];
    block->number = (Long)(entry->tagHigh & NUMBER_BITS) << 16
                    | entry->tagLow;
    block->valid = (entry->tagHigh >> VALID_SHIFT) & VALID_BITS;
    block->named = 0;
    block->age = age;
    block->locked = locked;
}

static int compareBlocks(const void *a, const void *b)
{
    const Block *x, *y;

    x = a;
    y = b;
    if (x->number != y->number)
        return x->number < y->number ? -1 : 1;
    return 0;
}

/* Photographie les tables. A faire avant de toucher au disque. */
int readCache(void)
{
    Entry *entry;
    Word link, age;
    int i;

    if (blocks == 0)
        blocks = malloc(slotCount * sizeof(Block));
    if (blocks == 0)
        return 0;

    _disable();
    blockCount = 0;
    age = 0;
    for (link = cache->oldest; link != END && age <= (Word)slotCount;
         link = entry->newer) {
        entry = (Entry *)(segment + link);
        if ((entry->tagHigh >> VALID_SHIFT & VALID_BITS)
            && blockCount < slotCount)
            addBlock(entry, age, 0);
        age++;
    }
    entry = (Entry *)(segment + cache->entries);        /* hors de la file */
    for (i = 0; i < slotCount; i++, entry++)
        if ((entry->tagHigh & LOCKED) && blockCount < slotCount)
            addBlock(entry, 0, 1);
    queueLength = age;
    lockedCount = cache->lockedCount;
    fromCache = cache->fromCache;
    fromDisk = cache->fromDisk;
    _enable();

    qsort(blocks, blockCount, sizeof(Block), compareBlocks);
    return 1;
}

Block *findBlock(Long number)
{
    Block key;

    key.number = number;
    return bsearch(&key, blocks, blockCount, sizeof(Block), compareBlocks);
}
