; INSTALL.ASM - installe le cache (CLEVERDRV) ou le retire (CLEVERDRV /U).
;
; Ce segment est place en dernier : les tables du cache le recouvrent.

_TEXT   SEGMENT WORD PUBLIC 'CODE'
_TEXT   ENDS
INIT    SEGMENT PARA PUBLIC 'INIT'
INIT    ENDS
DGROUP  GROUP   _TEXT, INIT

MULTIPLEX       EQU     0E7h
SIGNATURE       EQU     'CL'
ANSWER          EQU     'LC'
DEFAULT_KB      EQU     2048
MIN_KB          EQU     256
MAX_KB          EQU     8192            ; tout tient dans un segment de 64 Ko
MAX_DRIVES      EQU     4
WINDOW_SIZE     EQU     8192
HEADS_SIZE      EQU     512 * 2         ; HASH_SIZE dans CACHE.C
ENTRY_SIZE      EQU     10
E_ACUTE         EQU     82h             ; accents en page de code 850
A_GRAVE         EQU     85h
E_GRAVE         EQU     8Ah

cacheInfo       STRUC                   ; la structure cache de CACHE.C
entryCount      DW      ?
entries         DW      ?
oldest          DW      ?
newest          DW      ?
lockedCount     DW      ?
fromCache       DD      ?
fromDisk        DD      ?
cacheInfo       ENDS

driveInfo       STRUC
perTrack        DW      ?
perCylinder     DW      ?
shift           DW      ?
driveInfo       ENDS

; Block Device Structure : un lecteur, vu par IO.SYS
BDS_DISK        EQU     04h             ; numero pour INT 13h
BDS_RESERVED    EQU     09h
BDS_FATS        EQU     0Bh
BDS_ROOT        EQU     0Ch             ; entrees du repertoire racine
BDS_FAT_SIZE    EQU     11h
BDS_HIDDEN      EQU     17h             ; premier secteur de la partition

        EXTRN   newInt13:FAR, newInt2F:FAR, finishInstall:NEAR
        EXTRN   oldInt13:DWORD, oldInt2F:DWORD
        EXTRN   xmsDriver:DWORD, xmsHandle:WORD, driveCount:BYTE
        EXTRN   _ourSegment:WORD, _cache:cacheInfo, _heads:WORD, _window:WORD

        PUBLIC  install

INIT    SEGMENT
        ASSUME  CS:DGROUP, DS:DGROUP, ES:NOTHING, SS:NOTHING
residentEnd     LABEL   BYTE            ; les tables commencent ici

sizeKb          DW      DEFAULT_KB
paragraphs      DW      0

installedMsg    DB      'CLEVERDRV install', E_ACUTE, '.', 13, 10, '$'
removedMsg      DB      'CLEVERDRV retir', E_ACUTE, ' de la m', E_ACUTE, 'moire.'
                DB      13, 10, '$'
alreadyMsg      DB      'CLEVERDRV est d', E_ACUTE, 'j', A_GRAVE, ' install'
                DB      E_ACUTE, '.', 13, 10, '$'
smartdrvMsg     DB      'Retirez SMARTDRV : un seul cache suffit.', 13, 10, '$'
noXmsMsg        DB      'Il faut HIMEM.SYS.', 13, 10, '$'
noDiskMsg       DB      'Aucun disque dur.', 13, 10, '$'
lowXmsMsg       DB      'Pas assez de m', E_ACUTE, 'moire XMS.', 13, 10, '$'
lowMemoryMsg    DB      'Pas assez de m', E_ACUTE, 'moire sous 1 Mo. Essayez '
                DB      'sans LH, ou un cache plus petit.', 13, 10, '$'
notLoadedMsg    DB      'CLEVERDRV n', 39, 'est pas en m', E_ACUTE, 'moire.'
                DB      13, 10, '$'
hookedMsg       DB      'Impossible : un programme charg', E_ACUTE
                DB      ' apr', E_GRAVE, 's CLEVERDRV utilise les m', 88h
                DB      'mes interruptions.', 13, 10, '$'
usageMsg        DB      'Cache pour les disques durs, avec ', E_ACUTE
                DB      'criture imm', E_ACUTE, 'diate.', 13, 10, 13, 10
                DB      'CLEVERDRV [Ko]  Installe : 256 ', A_GRAVE, ' 8192 Ko, '
                DB      '2048 par d', E_ACUTE, 'faut', 13, 10
                DB      'CLEVERDRV /U    Retire de la m', E_ACUTE, 'moire'
                DB      13, 10, 13, 10
                DB      'DC montre et modifie son contenu.', 13, 10, '$'

install PROC    NEAR
        cld
        mov     si, 81h                 ; ligne de commande, dans le PSP
skipBlanks:
        lodsb
        cmp     al, ' '
        je      skipBlanks
        cmp     al, 9
        je      skipBlanks
        cmp     al, 13
        je      doInstall
        cmp     al, '/'
        jne     readSize
        lodsb
        and     al, 0DFh                ; en majuscule
        cmp     al, 'U'
        jne     usage
        jmp     uninstall
usage:  mov     dx, OFFSET DGROUP:usageMsg
        jmp     quitError

readSize:
        xor     bx, bx                  ; un nombre decimal
nextDigit:
        sub     al, '0'
        cmp     al, 9
        ja      usage
        cbw
        xchg    ax, bx
        mov     cx, 10
        mul     cx
        add     bx, ax
        cmp     bx, MAX_KB
        ja      usage
        lodsb
        cmp     al, 13
        je      sizeKnown
        cmp     al, ' '
        jne     nextDigit
sizeKnown:
        cmp     bx, MIN_KB
        jb      usage
        and     bl, 0FEh                ; des blocs entiers de 2 Ko
        mov     sizeKb, bx

doInstall:
        call    findResident
        jne     notYet
        mov     dx, OFFSET DGROUP:alreadyMsg
        jmp     quitError
notYet:
        mov     ax, 4A10h               ; SMARTDRV ?
        xor     bx, bx
        mov     cx, 0EBABh
        int     2Fh
        cmp     ax, 0BABEh
        jne     noSmartdrv
        mov     dx, OFFSET DGROUP:smartdrvMsg
        jmp     quitError
noSmartdrv:
        mov     ax, 4300h               ; HIMEM ?
        int     2Fh
        cmp     al, 80h
        je      hasXms
        mov     dx, OFFSET DGROUP:noXmsMsg
        jmp     quitError
hasXms: mov     ax, 4310h
        int     2Fh
        mov     WORD PTR xmsDriver, bx
        mov     WORD PTR xmsDriver+2, es
        mov     _ourSegment, cs

        call    readGeometry
        cmp     driveCount, 0
        jne     hasDisk
        mov     dx, OFFSET DGROUP:noDiskMsg
        jmp     quitError
hasDisk:
        call    alignBlocks
        call    placeTables
        jnc     hasRoom
        mov     dx, OFFSET DGROUP:lowMemoryMsg
        jmp     quitError
hasRoom:
        mov     dx, sizeKb
        mov     ah, 09h
        call    xmsDriver
        cmp     ax, 1
        je      hasMemory
        mov     dx, OFFSET DGROUP:lowXmsMsg
        jmp     quitError
hasMemory:
        mov     xmsHandle, dx

        mov     ax, 3513h
        int     21h
        mov     WORD PTR oldInt13, bx
        mov     WORD PTR oldInt13+2, es
        mov     ax, 352Fh
        int     21h
        mov     WORD PTR oldInt2F, bx
        mov     WORD PTR oldInt2F+2, es

        mov     es, ds:[2Ch]            ; l'environnement ne sert plus
        mov     ah, 49h
        int     21h
        mov     dx, OFFSET DGROUP:installedMsg
        mov     ah, 9
        int     21h
        mov     bx, paragraphs
        jmp     finishInstall
install ENDP

; Demande au BIOS la geometrie de chaque disque dur.
readGeometry PROC NEAR
        mov     di, OFFSET DGROUP:_cache + SIZE cacheInfo
        mov     dl, 80h
nextDisk:
        push    dx
        push    di
        mov     ah, 08h
        int     13h
        pop     di
        mov     bx, dx                  ; BH = derniere tete, BL = combien
        pop     dx                      ; de disques
        jc      noMoreDisks
        and     cx, 3Fh
        jz      noMoreDisks
        mov     al, dl
        sub     al, 80h
        cmp     al, bl
        jae     noMoreDisks
        mov     [di].driveInfo.perTrack, cx
        mov     al, bh
        xor     ah, ah
        inc     ax
        push    dx
        mul     cx
        pop     dx
        mov     [di].driveInfo.perCylinder, ax
        inc     driveCount
        add     di, SIZE driveInfo
        inc     dl
        cmp     dl, 80h + MAX_DRIVES
        jb      nextDisk
noMoreDisks:
        ret
readGeometry ENDP

; Decale les blocs pour que le premier cluster de la premiere partition de
; chaque disque commence un bloc. Ainsi, un bloc n'est pas partage entre
; deux fichiers, si les clusters font au moins 2 Ko.
alignBlocks PROC NEAR
        push    ds
        mov     ax, 0803h               ; DS:DI = le premier BDS
        int     2Fh
nextBds:
        cmp     di, 0FFFFh
        je      bdsDone
        mov     bl, ds:[di+BDS_DISK]
        sub     bl, 80h
        jb      skipBds
        cmp     bl, cs:driveCount
        jae     skipBds
        xor     bh, bh
        cmp     cs:aligned[bx], 0
        jne     skipBds
        mov     cs:aligned[bx], 1

        mov     al, ds:[di+BDS_FATS]
        xor     ah, ah
        mul     WORD PTR ds:[di+BDS_FAT_SIZE]
        add     ax, ds:[di+BDS_RESERVED]
        add     ax, ds:[di+BDS_HIDDEN]
        mov     dx, ds:[di+BDS_ROOT]
        mov     cl, 4
        shr     dx, cl                  ; 16 entrees par secteur
        add     ax, dx
        neg     ax
        and     ax, 3                   ; seuls les deux bits du bas comptent
        push    ax
        mov     ax, SIZE driveInfo
        mul     bx
        mov     bx, ax
        pop     ax
        add     bx, OFFSET DGROUP:_cache + SIZE cacheInfo
        mov     cs:[bx].driveInfo.shift, ax
skipBds:
        lds     di, ds:[di]
        jmp     nextBds
bdsDone:
        pop     ds
        ret
aligned         DB      MAX_DRIVES DUP (0)
alignBlocks ENDP

; Place le tampon et les tables apres la partie residente.
; Sortie : retenue = 1 si la memoire manque.
placeTables PROC NEAR
        mov     ax, OFFSET DGROUP:residentEnd
        mov     _window, ax
        add     ax, WINDOW_SIZE
        mov     _heads, ax
        add     ax, HEADS_SIZE
        mov     _cache.entries, ax
        mov     bx, ax
        mov     ax, sizeKb
        shr     ax, 1
        mov     _cache.entryCount, ax
        mov     cx, ENTRY_SIZE
        mul     cx
        add     ax, bx
        jc      tablesDone
        add     ax, 15
        jc      tablesDone
        mov     cl, 4
        shr     ax, cl
        mov     paragraphs, ax
        mov     bx, cs
        add     bx, ax
        cmp     ds:[2], bx              ; fin de la memoire accordee par DOS
tablesDone:
        ret
placeTables ENDP

uninstall PROC  NEAR
        call    findResident
        je      isLoaded
        mov     dx, OFFSET DGROUP:notLoadedMsg
        jmp     quitError
isLoaded:
        mov     bp, es                  ; BP = segment du CLEVERDRV resident

; Les deux vecteurs doivent encore pointer sur lui
        mov     ax, 3513h
        int     21h
        mov     ax, es
        cmp     ax, bp
        jne     hooked
        cmp     bx, OFFSET DGROUP:newInt13
        jne     hooked
        mov     ax, 352Fh
        int     21h
        mov     ax, es
        cmp     ax, bp
        jne     hooked
        cmp     bx, OFFSET DGROUP:newInt2F
        jne     hooked

        push    ds
        lds     dx, es:oldInt13
        mov     ax, 2513h
        int     21h
        lds     dx, es:oldInt2F
        mov     ax, 252Fh
        int     21h
        pop     ds
        mov     dx, es:xmsHandle
        mov     ah, 0Ah                 ; libere la memoire XMS
        call    es:xmsDriver
        mov     es, bp
        mov     ah, 49h                 ; libere son bloc memoire (ES)
        int     21h
        mov     dx, OFFSET DGROUP:removedMsg
        mov     ah, 9
        int     21h
        mov     ax, 4C00h
        int     21h
hooked: mov     dx, OFFSET DGROUP:hookedMsg
        jmp     quitError
uninstall ENDP

; Un CLEVERDRV est-il resident ? Sortie : ZF = 1 si oui, ES = son segment.
findResident PROC NEAR
        mov     ax, MULTIPLEX SHL 8
        mov     bx, SIGNATURE
        int     2Fh
        cmp     ax, ANSWER
        ret
findResident ENDP

quitError:
        mov     ah, 9
        int     21h
        mov     ax, 4C01h
        int     21h
INIT    ENDS

        END
