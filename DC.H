/* DC.H - declarations communes a DC et TESTDRV.
 *
 * Tout est compile en modele large (/AL) : un pointeur ordinaire peut
 * designer n'importe quelle adresse, y compris dans CLEVERDRV.
 */

typedef unsigned char Byte;
typedef unsigned int  Word;
typedef unsigned long Long;

#define BLOCK_SECTORS   4
#define BLOCK_KB        2

/* ----- RESIDENT.C : les tables de CLEVERDRV --------------------------- */

/* Un bloc du cache, tel qu'il etait lors de readCache() */
typedef struct {
    Long number;            /* numero du bloc, puis disque (bits 22-23) */
    Word valid;             /* bit n = 1 : le secteur n est en cache    */
    Word named;             /* bit n = 1 : on sait a qui il appartient  */
    Word age;               /* 0 = sera remplace le premier             */
    int  locked;
} Block;

extern Block *blocks;       /* blocs occupes, tries par numero          */
extern int  blockCount;     /* combien de blocs occupes                 */
extern int  lockedCount;    /* dont verrouilles                         */
extern int  queueLength;    /* places non verrouillees                  */
extern int  slotCount;      /* combien de places en tout                */
extern Long fromCache, fromDisk;        /* lectures depuis l'installation */

int    openCache(void);                 /* 0 si CLEVERDRV est absent    */
int    readCache(void);                 /* 0 si la memoire manque       */
int    isCachedDisk(int disk);          /* 0x80 : premier disque dur    */
Long   blockNumber(int disk, Long sector, Word *bit);   /* secteur absolu */
Long   blockSector(Block *block, int disk, int place);
Block *findBlock(Long number);          /* 0 si absent du cache         */

/* ----- FAT.C : le disque et ses fichiers ------------------------------ */

typedef struct {
    int    drive;           /* 0 = A:                                    */
    int    disk;            /* 0 = premier disque dur                    */
    Long   firstSector;     /* debut de la partition sur ce disque       */
    Word   sectorSize;
    Word   sectorsPerCluster;
    Word   fatStart;        /* secteurs : debut de la premiere FAT       */
    Word   sectorsPerFat;
    Word   rootStart;       /* debut du repertoire racine                */
    Word   dataStart;       /* debut du cluster 2                        */
    Word   lastCluster;
    Long   sectorCount;
    int    media;
    void  *driver;
    int    unit;            /* numero du lecteur pour ce pilote          */
    Byte **fat;             /* la FAT, par morceaux de FAT_CHUNK octets  */
} Volume;

typedef struct {
    char path[80];          /* un repertoire se termine par "\"          */
    Word firstCluster;
    Long sectors;           /* secteurs reellement utilises              */
    int  isDirectory;
} File;

typedef void (*Visitor)(Volume *volume, File *file);

char *openVolume(Volume *volume, int drive);    /* 0, ou un message      */
void  closeVolume(Volume *volume);
int   readSectors(Volume *volume, int throughCache, Long sector,
                  Word count, void *buffer);
Word  nextCluster(Volume *volume, Word cluster);        /* 0 a la fin    */
Long  clusterSector(Volume *volume, Word cluster);

/* Appelle visit() pour chaque fichier et repertoire. Si pattern n'est pas
 * nul, seulement pour les fichiers qui lui correspondent : un chemin
 * complet, avec des ? a la place des * (voir trueName). */
int   visitFiles(Volume *volume, char *pattern, Visitor visit);

/* ----- LOWLEVEL.ASM --------------------------------------------------- */

void *residentCache(void);              /* 0 si CLEVERDRV est absent     */
void  setBypass(int on);
int   lockBlock(Long number);           /* 0 si le bloc est absent       */
int   unlockBlock(Long number);
int   discardBlock(Long number);
void *listOfLists(void);                /* les listes internes de DOS    */
Byte *firstBds(void);
int   trueName(char *path, char *result);       /* 1 si le nom est bon   */
Word  callDriver(void *driver, void *request);  /* renvoie l'etat        */
