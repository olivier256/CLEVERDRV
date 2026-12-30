; CLEVERDR.ASM - partie residente : l'intermediaire entre DOS et le disque.
;
; DOS lit et ecrit les disques durs par INT 13h, fonctions 02h et 03h. On
; detourne ces deux fonctions ; CACHE.C decide quoi en faire.
;
; Convention d'appel C : arguments sur la pile, resultat dans AX,
; BP, SI, DI et DS preserves.

; L'ordre de ces declarations fixe l'ordre en memoire. INIT est le dernier :
; il ne sert qu'a l'installation, et les tables du cache prennent sa place.
_TEXT   SEGMENT WORD PUBLIC 'CODE'
_TEXT   ENDS
_DATA   SEGMENT WORD PUBLIC 'DATA'
_DATA   ENDS
CONST   SEGMENT WORD PUBLIC 'CONST'
CONST   ENDS
_BSS    SEGMENT WORD PUBLIC 'BSS'
_BSS    ENDS
INIT    SEGMENT PARA PUBLIC 'INIT'
INIT    ENDS

DGROUP  GROUP   _TEXT, _DATA, CONST, _BSS, INIT

MULTIPLEX       EQU     0E7h            ; notre numero pour INT 2Fh
SIGNATURE       EQU     'CL'            ; partage avec TABKEY, qui dit 'TK'
ANSWER          EQU     'LC'
STACK_SIZE      EQU     1024

        EXTRN   install:NEAR            ; INSTALL.ASM
        EXTRN   _diskRequest:NEAR, _resetCache:NEAR ; CACHE.C
        EXTRN   _lockBlock:NEAR, _unlockBlock:NEAR, _discardBlock:NEAR
        EXTRN   _cache:BYTE, _bypass:WORD
        EXTRN   _requestAX:WORD, _requestBX:WORD, _requestCX:WORD
        EXTRN   _requestDX:WORD, _requestES:WORD
        EXTRN   _resultAX:WORD, _resultError:WORD
        EXTRN   _blockLow:WORD, _blockHigh:WORD, _firstSector:WORD

        PUBLIC  newInt13, newInt2F, oldInt13, oldInt2F
        PUBLIC  xmsDriver, xmsHandle, driveCount, finishInstall
        PUBLIC  _ourSegment, _locate, _callDisk
        PUBLIC  _copyToCache, _copyFromCache

_DATA   SEGMENT
oldInt13        DD      0
oldInt2F        DD      0
xmsDriver       DD      0               ; remplis par INSTALL.ASM
xmsHandle       DW      0
driveCount      DB      0
_ourSegment     DW      0

busy            DB      0               ; 1 : le cache travaille deja
missedWrite     DB      0               ; 1 : une ecriture nous a echappe
disabled        DB      0               ; 1 : Windows est lance

; Commandes de INT 13h qui ne modifient pas le disque
harmless        DB      00h, 01h, 04h, 08h, 09h, 0Ah, 0Ch, 0Dh, 10h, 11h
                DB      14h, 15h, 41h, 42h, 44h, 47h, 48h
HARMLESS_COUNT  EQU     $ - harmless

; Une copie en memoire etendue. Handle 0 : l'adresse est segment:offset.
moveLength      DD      0
sourceHandle    DW      0
sourceAddress   DD      0
targetHandle    DW      0
targetAddress   DD      0

                EVEN
callerSP        DW      0
callerSS        DW      0
                DB      STACK_SIZE DUP (0)
stackTop        LABEL   WORD
_DATA   ENDS


_TEXT   SEGMENT
        ASSUME  CS:DGROUP, DS:NOTHING, ES:NOTHING, SS:NOTHING
        ORG     100h
start:  jmp     install

; ----------------------------------------------------------------------
; INT 13h
; ----------------------------------------------------------------------
newInt13 PROC   FAR
        cmp     dl, 80h                 ; les disquettes passent
        jb      passOn
        cmp     cs:disabled, 0
        jne     passOn
        push    ax
        mov     al, dl
        sub     al, 80h
        cmp     al, cs:driveCount
        pop     ax
        jae     passOn

        cmp     ah, 02h
        je      isRead
        cmp     ah, 03h
        je      isWrite

        push    es                      ; une autre commande : si elle
        push    di                      ; peut ecrire, on oublie tout
        push    cx
        push    ax
        push    cs
        pop     es
        mov     di, OFFSET DGROUP:harmless
        mov     cx, HARMLESS_COUNT
        mov     al, ah
        cld
        repne   scasb
        pop     ax
        pop     cx
        pop     di
        pop     es
        je      passOn
        cmp     cs:busy, 0
        jne     nestedWrite
        call    forgetAll
passOn: jmp     cs:oldInt13

isWrite:
        cmp     cs:busy, 0
        je      serve
nestedWrite:
        mov     cs:missedWrite, 1       ; trop tard pour bien faire :
        jmp     cs:oldInt13             ; on videra le cache en sortant
isRead: cmp     cs:busy, 0
        jne     passOn

serve:  mov     cs:busy, 1
        mov     cs:_requestAX, ax
        mov     cs:_requestBX, bx
        mov     cs:_requestCX, cx
        mov     cs:_requestDX, dx
        mov     cs:_requestES, es
        call    enterCache
        call    _diskRequest
        call    leaveCache
        mov     ax, cs:_resultAX
        sti
        cmp     cs:_resultError, 1      ; retenue = 1 si pas d'erreur
        cmc                             ; retenue = 1 si erreur
        ret     2                       ; garde les indicateurs
newInt13 ENDP

forgetAll PROC  NEAR
        push    ax
        mov     cs:busy, 1
        call    enterCache
        call    _resetCache
        call    leaveCache
        pop     ax
        ret
forgetAll ENDP

; Prepare l'appel d'une fonction C : registres sauves, notre pile, notre DS.
; leaveCache fait l'inverse, et garde AX. Appeler avec busy = 1.
enterCache PROC NEAR
        pop     cs:returnAddress
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        cli
        mov     cs:callerSS, ss
        mov     cs:callerSP, sp
        push    cs
        pop     ss
        mov     sp, OFFSET DGROUP:stackTop
        sti
        push    cs
        pop     ds
        push    cs
        pop     es
        cld
        jmp     cs:returnAddress
enterCache ENDP

leaveCache PROC NEAR
        pop     cs:returnAddress
        mov     cs:cResult, ax
        cmp     cs:missedWrite, 0
        je      nothingMissed
        mov     cs:missedWrite, 0
        call    _resetCache
nothingMissed:
        cli
        mov     ss, cs:callerSS
        mov     sp, cs:callerSP
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        mov     ax, cs:cResult
        mov     cs:busy, 0
        jmp     cs:returnAddress
leaveCache ENDP
returnAddress   DW      0
cResult         DW      0

; ----------------------------------------------------------------------
; INT 2Fh : les demandes de DC.EXE, et l'arrivee de Windows
; ----------------------------------------------------------------------
newInt2F PROC   FAR
        cmp     ah, MULTIPLEX
        je      maybeUs
        cmp     ax, 1605h               ; Windows demarre : il peut lire et
        je      windowsStarts           ; ecrire sans passer par INT 13h
        cmp     ax, 1606h
        je      windowsEnds
notUs:  jmp     cs:oldInt2F

windowsStarts:
        call    forgetAll
        mov     cs:disabled, 1
        jmp     notUs
windowsEnds:
        mov     cs:disabled, 0
        jmp     notUs

maybeUs:
        cmp     bx, SIGNATURE
        jne     notUs
        cmp     al, 1
        jb      whereIsCache
        cmp     al, 4
        je      setBypass
        ja      notUs

; AL = 1 : verrouille   2 : deverrouille   3 : jette   le bloc CX:DX
        mov     cs:busy, 1
        call    enterCache
        push    cx                      ; tagHigh
        push    dx                      ; tagLow
        cmp     al, 2
        jb      doLock
        je      doUnlock
        call    _discardBlock
        jmp     SHORT blockDone
doLock: call    _lockBlock
        jmp     SHORT blockDone
doUnlock:
        call    _unlockBlock
blockDone:
        add     sp, 4
        call    leaveCache
        iret

whereIsCache:                           ; ES:BX = la structure cache
        push    cs
        pop     es
        mov     bx, OFFSET DGROUP:_cache
        mov     ax, ANSWER
        iret
setBypass:                              ; CX = 1 : ignorer le cache
        mov     cs:_bypass, cx
        iret
newInt2F ENDP

; ----------------------------------------------------------------------
; Appeles par CACHE.C
; ----------------------------------------------------------------------
        ASSUME  DS:DGROUP

; void locate(Word cylinder, Word sectorsPerCylinder, Word position)
; Numero de secteur absolu, puis numero de bloc : un calcul sur 32 bits.
_locate PROC    NEAR
        push    bp
        mov     bp, sp
        mov     ax, [bp+4]
        mul     WORD PTR [bp+6]
        add     ax, [bp+8]
        adc     dx, 0
        mov     bx, ax
        and     bx, 3
        mov     _firstSector, bx
        shr     dx, 1
        rcr     ax, 1
        shr     dx, 1
        rcr     ax, 1
        mov     _blockLow, ax
        mov     _blockHigh, dx
        pop     bp
        ret
_locate ENDP

; void callDisk(Word ax, Word cx, Word dx, Word segment, Word offset)
_callDisk PROC  NEAR
        push    bp
        mov     bp, sp
        push    si
        push    di
        push    ds
        push    es
        mov     ax, [bp+4]
        mov     cx, [bp+6]
        mov     dx, [bp+8]
        mov     es, [bp+10]
        mov     bx, [bp+12]
        push    bp
        pushf
        cli
        call    cs:oldInt13
        pop     bp
        pop     es
        pop     ds
        mov     _resultAX, ax
        sbb     ax, ax                  ; 0, ou -1 si retenue
        neg     ax
        mov     _resultError, ax
        sti
        cld
        pop     di
        pop     si
        pop     bp
        ret
_callDisk ENDP

; int copyToCache(Word slot, Word sector, Word count, Word segment, Word offset)
_copyToCache PROC NEAR
        push    bp
        mov     bp, sp
        push    si
        call    slotAddress
        mov     WORD PTR targetAddress, ax
        mov     WORD PTR targetAddress+2, dx
        mov     ax, xmsHandle
        mov     targetHandle, ax
        mov     sourceHandle, 0
        mov     ax, [bp+12]
        mov     WORD PTR sourceAddress, ax
        mov     ax, [bp+10]
        mov     WORD PTR sourceAddress+2, ax
        jmp     SHORT moveBlock
_copyToCache ENDP

; int copyFromCache(Word slot, Word sector, Word count, Word segment, Word offset)
_copyFromCache PROC NEAR
        push    bp
        mov     bp, sp
        push    si
        call    slotAddress
        mov     WORD PTR sourceAddress, ax
        mov     WORD PTR sourceAddress+2, dx
        mov     ax, xmsHandle
        mov     sourceHandle, ax
        mov     targetHandle, 0
        mov     ax, [bp+12]
        mov     WORD PTR targetAddress, ax
        mov     ax, [bp+10]
        mov     WORD PTR targetAddress+2, ax
moveBlock::                             ; "::" : visible des deux routines
        mov     ax, [bp+8]              ; secteurs -> octets
        xchg    ah, al
        shl     ax, 1
        mov     WORD PTR moveLength, ax
        mov     si, OFFSET DGROUP:moveLength
        mov     ah, 0Bh
        call    xmsDriver               ; AX = 1 si tout va bien
        cld
        pop     si
        pop     bp
        ret
_copyFromCache ENDP

; DX:AX = slot * 2048 + sector * 512
slotAddress PROC NEAR
        mov     ax, 2048
        mul     WORD PTR [bp+4]
        mov     cx, [bp+6]
        xchg    ch, cl
        shl     cx, 1
        add     ax, cx
        adc     dx, 0
        ret
slotAddress ENDP

; ----------------------------------------------------------------------
; Fin de l'installation. Ce code est ici, et non dans INIT, parce que
; resetCache ecrit les tables par-dessus INIT.
; Entree : BX = nombre de paragraphes a garder.
; ----------------------------------------------------------------------
finishInstall PROC NEAR
        cli
        push    cs
        pop     ss
        mov     sp, OFFSET DGROUP:stackTop
        sti
        push    bx
        call    _resetCache
        mov     dx, OFFSET DGROUP:newInt2F
        mov     ax, 252Fh
        int     21h
        mov     dx, OFFSET DGROUP:newInt13
        mov     ax, 2513h
        int     21h
        pop     dx
        mov     ax, 3100h               ; termine et reste resident
        int     21h
finishInstall ENDP

_TEXT   ENDS

        END     start
