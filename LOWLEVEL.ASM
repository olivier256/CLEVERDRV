; LOWLEVEL.ASM - ce que le C ne sait pas dire : interruptions dont les
; reponses arrivent dans BP, ES ou DS, et appel direct d'un pilote de disque.
;
; Convention C, modele large : resultat dans AX, ou DX:AX pour un pointeur.
; BP, SI, DI et DS sont preserves.

        .MODEL  LARGE, C

MULTIPLEX       EQU     0E7h            ; voir CLEVERDR.ASM
SIGNATURE       EQU     'CL'
ANSWER          EQU     'LC'

        .CODE

; void *residentCache(void)
residentCache PROC USES si di
        mov     ax, MULTIPLEX SHL 8
        mov     bx, SIGNATURE
        int     2Fh
        mov     dx, es
        cmp     ax, ANSWER
        mov     ax, bx
        je      present
        xor     ax, ax
        xor     dx, dx
present:
        ret
residentCache ENDP

; void setBypass(int on)
setBypass PROC USES si di, on:WORD
        mov     cx, on
        mov     ax, (MULTIPLEX SHL 8) + 4
        mov     bx, SIGNATURE
        int     2Fh
        ret
setBypass ENDP

; int lockBlock(Long number), etc. : meme appel, numero de fonction different
lockBlock PROC USES si di, number:DWORD
        mov     dx, WORD PTR number
        mov     cx, WORD PTR number+2
        mov     ax, (MULTIPLEX SHL 8) + 1
        mov     bx, SIGNATURE
        int     2Fh
        ret
lockBlock ENDP

unlockBlock PROC USES si di, number:DWORD
        mov     dx, WORD PTR number
        mov     cx, WORD PTR number+2
        mov     ax, (MULTIPLEX SHL 8) + 2
        mov     bx, SIGNATURE
        int     2Fh
        ret
unlockBlock ENDP

discardBlock PROC USES si di, number:DWORD
        mov     dx, WORD PTR number
        mov     cx, WORD PTR number+2
        mov     ax, (MULTIPLEX SHL 8) + 3
        mov     bx, SIGNATURE
        int     2Fh
        ret
discardBlock ENDP

; Byte *firstBds(void)
firstBds PROC USES si di ds
        mov     ax, 0803h
        int     2Fh
        mov     dx, ds
        mov     ax, di
        ret
firstBds ENDP

; void *listOfLists(void) : l'adresse des listes internes de DOS
listOfLists PROC USES si di
        mov     ah, 52h
        int     21h
        mov     dx, es
        mov     ax, bx
        ret
listOfLists ENDP

; int trueName(char *path, char *result)
; Chemin complet, en majuscules, SUBST et * resolus.
trueName PROC USES si di ds, path:PTR BYTE, result:PTR BYTE
        lds     si, path
        les     di, result
        mov     ah, 60h
        int     21h
        mov     ax, 0
        jc      done
        inc     ax
done:   ret
trueName ENDP

; Word callDriver(void *driver, void *request)
; Un pilote DOS s'appelle en deux temps : la routine "strategy" recoit
; l'adresse de la requete, puis la routine "interrupt" l'execute.
callDriver PROC USES si di ds, driver:PTR BYTE, request:PTR BYTE
        LOCAL   routine:DWORD
        lds     si, driver
        mov     WORD PTR routine+2, ds
        mov     ax, [si+6]              ; strategy
        mov     WORD PTR routine, ax
        les     bx, request
        push    bp
        push    ds
        push    si
        call    routine
        pop     si
        pop     ds
        pop     bp
        mov     ax, [si+8]              ; interrupt
        mov     WORD PTR routine, ax
        push    bp
        call    routine
        pop     bp
        cld
        les     bx, request
        mov     ax, es:[bx+3]           ; etat : bit 15 = erreur
        ret
callDriver ENDP

        END
