; V1KPROBE: 32-bit I/O, and reads above 1 MB from real mode.
; Small model, Watcom cdecl. Needs a 386 (any PC with PCI has one).
.model small
.386p
.data
gdt     dw 0,0,0,0                      ; null
        dw 0FFFFh,0,9200h,008Fh         ; data, base 0, 4 GB, writable
gdtr    dw 15
gdtb    dd 0
.code
        public ind_, outd_, insd_, linrd_, machine_sw_

; unsigned long ind(unsigned port)      ax -> dx:ax
ind_    proc near
        mov     dx,ax
        in      eax,dx
        mov     edx,eax
        shr     edx,16
        ret
ind_    endp

; void outd(unsigned port, unsigned hi, unsigned lo)   ax, dx, bx
outd_   proc near
        push    cx
        mov     cx,ax
        mov     ax,dx
        shl     eax,16
        mov     ax,bx
        mov     dx,cx
        out     dx,eax
        pop     cx
        ret
outd_   endp

; void insd(unsigned port, void near *buf, unsigned n)  ax, dx, bx
insd_   proc near
        push    cx
        push    di
        push    es
        push    ds
        pop     es
        mov     di,dx
        mov     dx,ax
        mov     cx,bx
        cld
        rep     insd
        pop     es
        pop     di
        pop     cx
        ret
insd_   endp

; void linrd(unsigned hi, unsigned lo, void near *buf, unsigned n)  ax, dx, bx, cx
; n doublewords from the physical address hi:lo. Real mode, no paging.
linrd_  proc near
        push    esi
        push    di
        push    fs
        pushf
        shl     eax,16
        mov     ax,dx
        mov     esi,eax
        mov     di,bx
        xor     eax,eax
        mov     ax,ds
        shl     eax,4
        xor     edx,edx
        mov     dx,offset DGROUP:gdt
        add     eax,edx
        mov     gdtb,eax
        cli
        lgdt    fword ptr gdtr
        mov     eax,cr0
        or      al,1
        mov     cr0,eax
        jmp     short pm
pm:     mov     dx,8
        mov     fs,dx
        and     al,0FEh
        mov     cr0,eax
        jmp     short rm
rm:     jcxz    done
next:   mov     eax,dword ptr fs:[esi]
        mov     dword ptr [di],eax
        add     esi,4
        add     di,4
        dec     cx
        jnz     next
done:   popf
        pop     fs
        pop     di
        pop     esi
        ret
linrd_  endp

; unsigned machine_sw(void): bit 0 set under EMM386, Windows and the like
machine_sw_ proc near
        smsw    ax
        ret
machine_sw_ endp
        end
