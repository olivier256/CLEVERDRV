/* CACHE.C - le cache lui-meme : quoi garder, quoi jeter.
 *
 * Le contenu des blocs (2 Ko, soit 4 secteurs) est en memoire XMS. Ici, on
 * ne garde qu'une entree de 10 octets par bloc : son tag, qui dit de quel
 * endroit du disque il vient, et sa position dans la file d'anciennete.
 *
 * Toute ecriture va d'abord sur le disque : le cache n'a jamais raison
 * contre lui, et couper le courant ne perd rien.
 *
 * Aucune bibliotheque C ici : ce code reste en memoire. Les variables sont
 * toutes initialisees pour rester dans _DATA (voir CLEVERDR.ASM).
 */

typedef unsigned char Byte;
typedef unsigned int  Word;

#define BLOCK_SECTORS   4
#define WINDOW_BLOCKS   4       /* on lit 8 Ko d'avance : 4 blocs       */
#define WINDOW_SECTORS  16
#define HASH_SIZE       512     /* INSTALL.ASM reserve la place         */
#define MAX_DRIVES      4

#define READ            2       /* commandes de INT 13h                 */
#define WRITE           3

/* Le mot tagHigh : ...L VVVV DDNN NNNN */
#define TAG_BITS        0x00FF  /* NN : suite du numero, DD : disque    */
#define VALID_SHIFT     8       /* VVVV : un bit par secteur present    */
#define VALID_BITS      0x0F00
#define LOCKED          0x1000  /* L : verrouille, donc hors de la file */

typedef struct entry {
    Word tagLow;                /* numero du bloc sur le disque         */
    Word tagHigh;
    struct entry *newer;        /* la file, du plus ancien au plus recent */
    struct entry *older;
    struct entry *next;         /* suivant dans la meme case de hachage */
} Entry;

typedef struct {
    Word sectorsPerTrack;
    Word sectorsPerCylinder;
    Word shift;                 /* aligne les blocs sur les clusters    */
} Drive;

/* Lu par DC.EXE : garder le meme ordre que dans DC.H */
struct {
    Word   entryCount;
    Entry *entries;
    Entry *oldest;
    Entry *newest;
    Word   lockedCount;
    unsigned long fromCache;    /* lectures sans acces au disque        */
    unsigned long fromDisk;
    Drive  drives[MAX_DRIVES];
} cache = { 0 };

Entry **heads = 0;              /* tables placees apres le programme,   */
Byte   *window = 0;             /* par INSTALL.ASM                      */
int     bypass = 0;             /* 1 : les lectures ignorent le cache   */

/* La demande en cours : les registres de INT 13h */
Word requestAX = 0, requestBX = 0, requestCX = 0, requestDX = 0;
Word requestES = 0;
Word resultAX = 0;
int  resultError = 0;           /* la retenue rendue par le BIOS        */

Word blockLow = 0, blockHigh = 0;       /* resultat de locate()         */
Word firstSector = 0;

/* CLEVERDR.ASM */
extern Word ourSegment;
void locate(Word cylinder, Word sectorsPerCylinder, Word position);
void callDisk(Word ax, Word cx, Word dx, Word segment, Word offset);
int  copyToCache(Word slot, Word sector, Word count, Word segment, Word offset);
int  copyFromCache(Word slot, Word sector, Word count, Word segment, Word offset);


static Entry **headOf(Word low, Word high)
{
    return &heads[(low ^ ((high & TAG_BITS) << 1)) & (HASH_SIZE - 1)];
}

static Entry *find(Word low, Word high)
{
    Entry *entry;

    for (entry = *headOf(low, high); entry; entry = entry->next)
        if (entry->tagLow == low && (entry->tagHigh & TAG_BITS) == high)
            return entry;
    return 0;
}

static void unlink(Entry *entry)
{
    if (entry->newer)
        entry->newer->older = entry->older;
    else
        cache.newest = entry->older;
    if (entry->older)
        entry->older->newer = entry->newer;
    else
        cache.oldest = entry->newer;
}

static void makeNewest(Entry *entry)
{
    entry->newer = 0;
    entry->older = cache.newest;
    if (cache.newest)
        cache.newest->newer = entry;
    else
        cache.oldest = entry;
    cache.newest = entry;
}

static void makeOldest(Entry *entry)
{
    entry->older = 0;
    entry->newer = cache.oldest;
    if (cache.oldest)
        cache.oldest->older = entry;
    else
        cache.newest = entry;
    cache.oldest = entry;
}

static void touch(Entry *entry)
{
    if (entry->tagHigh & LOCKED || entry == cache.newest)
        return;
    unlink(entry);
    makeNewest(entry);
}

/* Efface le tag. L'entree doit encore etre dans la file, ou y retourner. */
static void clearTag(Entry *entry)
{
    Entry **link;

    if ((entry->tagHigh & VALID_BITS) == 0)
        return;                         /* deja libre */
    link = headOf(entry->tagLow, entry->tagHigh);
    while (*link != entry)
        link = &(*link)->next;
    *link = entry->next;
    entry->tagHigh = 0;
}

static void discard(Entry *entry)
{
    if (entry->tagHigh & LOCKED)
        cache.lockedCount--;
    else
        unlink(entry);
    clearTag(entry);
    makeOldest(entry);
}

/* Vide tout, verrous compris. */
void resetCache(void)
{
    Word i;
    Entry *entry;

    for (i = 0; i < HASH_SIZE; i++)
        heads[i] = 0;
    cache.oldest = 0;
    cache.newest = 0;
    cache.lockedCount = 0;
    entry = cache.entries;
    for (i = 0; i < cache.entryCount; i++) {
        entry->tagHigh = 0;
        makeNewest(entry);
        entry++;
    }
}

/* Donne une entree au bloc, en jetant le plus ancien. 0 : tout est
 * verrouille. L'appelant doit marquer au moins un secteur valide. */
static Entry *allocate(Word low, Word high)
{
    Entry *entry, **head;

    entry = cache.oldest;
    if (entry == 0)
        return 0;
    clearTag(entry);
    entry->tagLow = low;
    entry->tagHigh = high;
    head = headOf(low, high);
    entry->next = *head;
    *head = entry;
    return entry;
}

static Word slotOf(Entry *entry)
{
    /* La table peut depasser 32 Ko : on compte sans signe. */
    return ((Word)entry - (Word)cache.entries) / sizeof(Entry);
}

/* Combien de secteurs traiter dans ce bloc, et leurs bits. */
static Word part(Word sector, Word count, Word *mask)
{
    Word n;

    n = BLOCK_SECTORS - sector;
    if (n > count)
        n = count;
    *mask = ((1 << n) - 1) << (sector + VALID_SHIFT);
    return n;
}

/* Range dans le cache des secteurs identiques a ceux du disque. */
static void store(Word low, Word high, Word sector, Word count,
                  Word segment, Word offset)
{
    Entry *entry;
    Word n, mask;

    while (count) {
        n = part(sector, count, &mask);
        entry = find(low, high);
        if (entry == 0)
            entry = allocate(low, high);
        if (entry) {
            entry->tagHigh |= mask;
            if (copyToCache(slotOf(entry), sector, n, segment, offset))
                touch(entry);
            else
                discard(entry);
        }
        offset += n * 512;
        count -= n;
        sector = 0;
        if (++low == 0)
            high++;
    }
}

static void forget(Word low, Word high, Word sector, Word count)
{
    Entry *entry;
    Word n, mask;

    while (count) {
        n = part(sector, count, &mask);
        entry = find(low, high);
        if (entry)
            discard(entry);
        count -= n;
        sector = 0;
        if (++low == 0)
            high++;
    }
}

/* Sert la demande si tous ses secteurs sont en cache : un premier tour
 * pour verifier, un second pour copier. */
static int readFromCache(Word count)
{
    Entry *entry;
    Word low, high, sector, left, n, mask, offset;
    int copying;

    for (copying = 0; copying < 2; copying++) {
        low = blockLow;
        high = blockHigh;
        sector = firstSector;
        offset = requestBX;
        for (left = count; left; left -= n) {
            n = part(sector, left, &mask);
            entry = find(low, high);
            if (entry == 0 || (entry->tagHigh & mask) != mask)
                return 0;
            if (copying) {
                if (!copyFromCache(slotOf(entry), sector, n,
                                   requestES, offset))
                    return 0;
                touch(entry);
            }
            offset += n * 512;
            sector = 0;
            if (++low == 0)
                high++;
        }
    }
    return 1;
}

/* Une petite lecture : on lit les 8 Ko qui l'entourent, sans sortir du
 * cylindre. 0 si ce n'est pas possible ; la lecture normale prend le relais. */
static int readAhead(Drive *drive, Word position, Word count)
{
    Word before, start, length, skipped;

    before = (blockLow & (WINDOW_BLOCKS - 1)) * BLOCK_SECTORS + firstSector;
    if (before + count > WINDOW_SECTORS)
        return 0;

    skipped = 0;                        /* debut de fenetre inaccessible */
    if (before > position)
        skipped = before - position;
    start = position - (before - skipped);
    length = WINDOW_SECTORS - skipped;
    if (start + length > drive->sectorsPerCylinder)
        length = drive->sectorsPerCylinder - start;

    callDisk((READ << 8) | length,
             (requestCX & 0xFFC0) | (start % drive->sectorsPerTrack + 1),
             (start / drive->sectorsPerTrack << 8) | (requestDX & 0xFF),
             ourSegment, (Word)window);
    if (resultError)
        return 0;

    store((blockLow & ~(WINDOW_BLOCKS - 1)) + skipped / BLOCK_SECTORS,
          blockHigh, skipped % BLOCK_SECTORS, length,
          ourSegment, (Word)window);
    return readFromCache(count);
}

/* Une lecture ou une ecriture sur un disque dur. */
void diskRequest(void)
{
    Drive *drive;
    Word count, position, room;
    int writing, usable;

    writing = (requestAX >> 8 == WRITE);
    count = requestAX & 0xFF;
    drive = &cache.drives[requestDX & 0x7F];
    position = (requestDX >> 8) * drive->sectorsPerTrack
               + (requestCX & 0x3F) - 1;
    locate((requestCX >> 8) | ((requestCX & 0xC0) << 2),
           drive->sectorsPerCylinder, position + drive->shift);
    blockHigh |= (requestDX & 0x7F) << 6;

    /* Le tampon doit tenir dans son segment de 64 Ko */
    room = requestBX ? (0 - requestBX) >> 9 : 128;
    usable = (count > 0 && count <= room && (requestCX & 0x3F));

    if (!writing && usable && !bypass) {
        if (readFromCache(count)) {
            cache.fromCache++;
            resultAX = count;
            resultError = 0;
            return;
        }
        cache.fromDisk++;
        if (readAhead(drive, position, count)) {
            resultAX = count;
            return;
        }
    }

    callDisk(requestAX, requestCX, requestDX, requestES, requestBX);

    if (writing) {
        if (!usable)
            resetCache();
        else if (resultError)
            forget(blockLow, blockHigh, firstSector, count);
        else
            store(blockLow, blockHigh, firstSector, count,
                  requestES, requestBX);
    } else if (usable && !bypass && !resultError)
        store(blockLow, blockHigh, firstSector, count, requestES, requestBX);
}

/* ----- Demandes de DC.EXE ----------------------------------------------- */

/* Sort le bloc de la file : il ne sera plus remplace. */
int lockBlock(Word low, Word high)
{
    Entry *entry;

    entry = find(low, high);
    if (entry == 0)
        return 0;
    if ((entry->tagHigh & LOCKED) == 0) {
        unlink(entry);
        entry->tagHigh |= LOCKED;
        cache.lockedCount++;
    }
    return 1;
}

int unlockBlock(Word low, Word high)
{
    Entry *entry;

    entry = find(low, high);
    if (entry == 0 || (entry->tagHigh & LOCKED) == 0)
        return 0;
    entry->tagHigh &= ~LOCKED;
    cache.lockedCount--;
    makeNewest(entry);
    return 1;
}

int discardBlock(Word low, Word high)
{
    Entry *entry;

    entry = find(low, high);
    if (entry == 0)
        return 0;
    discard(entry);
    return 1;
}
