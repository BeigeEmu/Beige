; PC-98 test floppy: starts from a 1.25 MB disk (77x2x8x1024) without an operating system and
; tests the floppy drive, the bus mouse, the printer and the S3 window accelerators:
; the PC-9821Ap2's own, the PC-9801-85 and the MELCO WSN-V2/V4.
; Build the image with mkimage.py (needs NASM).
;
; Keys: P prints through INT 1Ah, D through port 40h; R reads the whole disk back, W writes the
; last track and checks it; A, B and M draw two rows of eight colour bars with the S3's engine
; (the second is a copy), T returns to the text screen. The mouse counters are always shown.
bits 16
cpu 386
org 0
start:
  jmp short go
  nop
  db 'BEIGE98 '
  dw 1024
  db 1
  dw 1
  db 2
  dw 192
  dw 1232
  db 0feh
  dw 2,8,2
go:
  cli
  mov ax,cs
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0fffeh
  sti
  xor ax,ax
  mov es,ax
  mov al,[es:584h]
  push cs
  pop es
  mov [drv],al
  mov ah,0ch
  int 18h
  call cls
  mov di,0
  mov si,m1
  call puts
  mov al,[drv]
  call hex8
  ; sectors 2..8 of track 0 hold the rest
  mov cx,3
.r: push cx
  mov ah,56h
  mov al,[drv]
  mov bx,7*1024
  mov cx,0300h
  mov dx,0002h
  mov bp,1024
  int 1bh
  pop cx
  jnc part2
  loop .r
  mov si,m2
  call puts
  jmp $
cls:
  push es
  mov ax,0a000h
  mov es,ax
  xor di,di
  mov cx,2000
  mov ax,20h
  rep stosw
  mov ax,0a200h
  mov es,ax
  xor di,di
  mov cx,2000
  mov ax,0e1h
  rep stosw
  pop es
  ret
putc: ; al at A000:di
  push es
  push word 0a000h
  pop es
  xor ah,ah
  stosw
  pop es
  ret
puts:
  lodsb
  or al,al
  jz .e
  call putc
  jmp puts
.e: ret
hex8:
  push ax
  shr al,4
  call .n
  pop ax
  and al,15
.n: cmp al,10
  sbb al,69h
  das
  jmp putc
hex16:
  push ax
  mov al,ah
  call hex8
  pop ax
  jmp hex8
drv db 0
m1 db 'BOOT OK, DA/UA=',0
m2 db ' READ ERROR',0
times 1024-($-$$) db 0
;---------------------------------------------------------------- part 2
part2:
  mov di,160
  mov si,m3
  call puts
  ; mouse: 8255 mode 93h, hook INT 15h (slave IR5)
  xor ax,ax
  mov es,ax
  cli
  mov word [es:15h*4],irq
  mov [es:15h*4+2],cs
  push cs
  pop es
  mov dx,7fdfh
  mov al,93h
  out dx,al
  in al,0ah
  and al,0dfh
  out 0ah,al
  mov dx,7fddh
  mov al,0
  out dx,al
  sti
main:
  call mouse
  mov di,160*4
  mov si,mm
  call puts
  mov ax,[mx]
  call hex16
  mov si,my_
  call puts
  mov ax,[my]
  call hex16
  mov si,mb
  call puts
  mov al,[btn]
  call hex8
  mov si,mi
  call puts
  mov ax,[irqs]
  call hex16
  mov ah,1
  int 18h
  or bh,bh
  jz main
  mov ah,0
  int 18h
  cmp al,'p'
  je prbios
  cmp al,'d'
  je prdir
  cmp al,'r'
  je rdall
  cmp al,'w'
  je wrtr
  cmp al,'a'
  je s3a
  cmp al,'b'
  je s3b
  cmp al,'m'
  je s3m
  cmp al,'t'
  je s3off
  push ax
  mov di,160*20
  mov si,mk
  call puts
  pop ax
  call hex16
  jmp main
irq:
  push ax
  inc word [cs:irqs]
  mov al,20h
  out 8,al
  out 0,al
  pop ax
  iret
; latch and read the counters (HC=1 holds and clears them)
mouse:
  cli
  mov dx,7fddh
  mov al,90h
  out dx,al
  call rn
  mov bl,al
  mov al,0b0h
  out dx,al
  call rn
  shl al,4
  or bl,al
  mov al,0d0h
  out dx,al
  call rn
  mov bh,al
  mov al,0f0h
  out dx,al
  push dx
  mov dx,7fd9h
  in al,dx
  pop dx
  mov ah,al
  not ah
  and ah,0a0h
  mov [btn],ah
  and al,15
  shl al,4
  or bh,al
  mov al,0
  out dx,al
  sti
  movsx ax,bl
  add [mx],ax
  movsx ax,bh
  add [my],ax
  ret
rn: push dx
  mov dx,7fd9h
  in al,dx
  pop dx
  and al,15
  ret
; printer through the BIOS
prbios:
  mov ah,10h
  int 1ah
  push ax
  mov si,pt1
.l: lodsb
  or al,al
  jz .e
  mov ah,11h
  int 1ah
  mov [last],ah
  jmp .l
.e: mov di,160*8
  mov si,mp1
  call puts
  pop ax
  mov al,ah
  call hex8
  mov al,' '
  call putc
  mov al,[last]
  call hex8
  jmp main
; printer through ports 40h/42h/46h
prdir:
  mov si,pt2
  mov word [cnt],0
.l: lodsb
  or al,al
  jz .e
  mov ah,al
  mov cx,0ffffh
.b: in al,42h
  test al,4
  jnz .ok
  loop .b
  jmp .e
.ok: mov al,ah
  out 40h,al
  mov al,0eh     ; PC7=0: strobe
  out 46h,al
  out 5fh,al
  out 5fh,al
  mov al,0fh
  out 46h,al
  inc word [cnt]
  jmp .l
.e: mov di,160*9
  mov si,mp2
  call puts
  mov ax,[cnt]
  call hex16
  jmp main
; read all of the disk from track 1, one track at a time; each sector starts with its number
rdall:
  mov word [cnt],0
  mov word [bad],0
  mov bp,8
.t: mov [lba],bp
  call trk
  mov ah,56h
  mov bx,8192
  push es
  push word 3000h
  pop es
  xor bp,bp
  int 1bh
  jnc .g
  inc word [bad]
  mov [last],ah
  pop es
  jmp .n
.g: xor si,si
  mov cx,8
  mov ax,[lba]
.c: cmp [es:si],ax
  jne .x
  cmp [es:si+1022],ax
  jne .x
  inc word [cnt]
  jmp .y
.x: inc word [bad]
.y: inc ax
  add si,1024
  loop .c
  pop es
.n: mov bp,[lba]
  add bp,8
  cmp bp,1232
  jb .t
  mov di,160*11
  mov si,mr
  call puts
  mov ax,[cnt]
  call hex16
  mov si,mr2
  call puts
  mov ax,[bad]
  call hex16
  mov al,' '
  call putc
  mov al,[last]
  call hex8
  jmp main
trk: ; bp=lba of a track start -> al, cx, dx
  mov ax,bp
  shr ax,3
  mov dh,al
  and dh,1
  shr al,1
  mov cl,al
  mov ch,3
  mov dl,1
  mov al,[drv]
  ret
; write the last track with a pattern, read it back
wrtr:
  push es
  push word 3000h
  pop es
  xor di,di
  mov cx,4096
  mov ax,1234h
.f: stosw
  add ax,7
  loop .f
  mov bp,1224
  call trk
  mov ah,55h
  mov bx,8192
  xor bp,bp
  int 1bh
  mov [last],ah
  xor di,di
  xor ax,ax
  mov cx,4096
  rep stosw
  mov bp,1224
  call trk
  mov ah,56h
  mov bx,8192
  xor bp,bp
  int 1bh
  mov [last+1],ah
  xor di,di
  mov cx,4096
  mov ax,1234h
  mov word [bad],0
.v: scasw
  je .o
  inc word [bad]
.o: add ax,7
  loop .v
  pop es
  mov di,160*12
  mov si,mw
  call puts
  mov ax,[last]
  call hex16
  mov si,mr2
  call puts
  mov ax,[bad]
  call hex16
  jmp main
;---------------------------------------------------------------- S3
s3a: ; PC-9821Ap2 onboard, FAAh
  mov word [ix],0faah
  jmp s3w
s3b: ; PC-9801-85, FA2h
  mov word [ix],0fa2h
s3w:
  mov byte [melco],0
  mov dx,[ix]
  mov al,0
  out dx,al
  inc dx
  in al,dx
  mov [id],al
  mov ax,5f01h
  call wab
  mov ax,0002h
  cmp word [ix],0faah
  jne .n
  call wab
.n: mov ax,0103h
  call wab
  push es
  push word 0df00h
  pop es
  mov byte [es:2],1      ; POS enable (PC-9801-85)
  pop es
  call draw
  mov ax,0303h
  call wab
  jmp shown
wab: ; al=index ah=data
  mov dx,[ix]
  out dx,al
  inc dx
  mov al,ah
  out dx,al
  ret
s3m: ; MELCO WSN
  mov byte [melco],1
  mov dx,59e3h
  in al,dx
  mov [id],al
  mov dx,54e3h
  mov al,0ffh
  out dx,al
  mov dx,54e2h
  mov al,42h        ; PCI configuration space at E0000h
  out dx,al
  push es
  push word 0e000h
  pop es
  mov byte [es:4],3
  mov eax,[es:0]
  mov [pci],eax
  pop es
  call draw
  mov dx,54e2h
  mov al,3
  out dx,al
  jmp shown
s3off:
  cmp byte [melco],0
  je .w
  mov dx,54e2h
  mov al,0
  out dx,al
  jmp main
.w: mov ax,0103h
  call wab
  jmp main
shown:
  mov di,160*14
  mov si,ms
  call puts
  mov al,[id]
  call hex8
  mov si,ms2
  call puts
  mov al,[chip]
  call hex8
  mov si,ms3
  call puts
  mov ax,[pci+2]
  call hex16
  mov ax,[pci]
  call hex16
  jmp main
; vo: byte al to VGA port dx
vo: push es
  push bx
  mov bx,dx
  cmp byte [melco],0
  jne .m
  push word 0df00h
  pop es
  sub bx,200h
  mov [es:bx],al
  jmp .e
.m: push word 0e000h
  pop es
  mov [es:bx],al
.e: pop bx
  pop es
  ret
vi: push es
  push bx
  mov bx,dx
  cmp byte [melco],0
  jne .m
  push word 0df00h
  pop es
  sub bx,200h
  mov al,[es:bx]
  jmp .e
.m: push word 0e000h
  pop es
  mov al,[es:bx]
.e: pop bx
  pop es
  ret
; ao: word ax to accelerator port dx
ao: push es
  push bx
  push ax
  cmp byte [melco],0
  jne .m
  push word 0df00h
  pop es
  movzx bx,dh
  add bx,1feh
  add bl,dl
  sub bl,0e8h
  jmp .e
.m: mov al,02h
  test dh,80h
  jz .p
  mov al,06h
.p: push dx
  mov dx,54e2h
  out dx,al
  pop dx
  mov bx,dx
  and bh,7fh
  push word 0e000h
  pop es
.e: pop ax
  mov [es:bx],ax
  pop bx
  pop es
  ret
ai: push es
  push bx
  cmp byte [melco],0
  jne .m
  push word 0df00h
  pop es
  movzx bx,dh
  add bx,1feh
  add bl,dl
  sub bl,0e8h
  jmp .e
.m: mov al,06h
  push dx
  mov dx,54e2h
  out dx,al
  pop dx
  mov bx,dx
  and bh,7fh
  push word 0e000h
  pop es
.e: mov ax,[es:bx]
  pop bx
  pop es
  ret
idle:
  push cx
  push dx
  mov cx,0
.l: mov dx,9ae8h
  call ai
  test ax,200h
  jz .e
  loop .l
.e: pop dx
  pop cx
  ret
pair: ; al=index ah=data dx=index port
  call vo
  inc dx
  mov al,ah
  call vo
  dec dx
  ret
tbl: ; si -> index,data .. ff ; dx=port
  lodsw
  cmp al,0ffh
  je .e
  call pair
  jmp tbl
.e: ret
draw:
  cmp byte [melco],0
  je .a
  push dx
  mov dx,54e2h
  mov al,2
  out dx,al
  pop dx
.a: mov dx,3c2h
  mov al,0e3h
  call vo
  mov dx,3c4h
  mov si,tseq
  call tbl
  mov dx,3d4h
  mov si,tcrt
  call tbl
  mov al,30h
  call vo
  inc dx
  call vi
  mov [chip],al
  mov dx,3ceh
  mov si,tgr
  call tbl
  mov dx,3dah
  call vi
  mov dx,3c0h
  xor bl,bl
.at: mov al,bl
  call vo
  call vo
  inc bl
  cmp bl,16
  jb .at
  mov si,tat
  mov cx,10
.at2: lodsb
  call vo
  loop .at2
  mov al,20h
  call vo
  mov dx,3c6h
  mov al,0ffh
  call vo
  mov dx,3c8h
  mov al,0
  call vo
  inc dx
  xor bl,bl
.pal: ; 0..7: bits RGB, the rest a grey ramp
  cmp bl,8
  jae .gr
  mov cx,3
  mov bh,bl
.p3: mov al,0
  test bh,4
  jz .p4
  mov al,0ffh
.p4: call vo
  shl bh,1
  loop .p3
  jmp .pn
.gr: mov al,bl
  shr al,2
  call vo
  call vo
  call vo
.pn: inc bl
  jnz .pal
  ; accelerator
  mov dx,4ae8h
  mov ax,1
  call ao
  mov si,tacc
.ac: lodsw
  or ax,ax
  jz .fill
  mov dx,ax
  lodsw
  call ao
  jmp .ac
.fill:
  ; clear, then 8 bars, then a copy of them
  mov word [rx],0
  mov word [ry],0
  mov word [rw],639
  mov word [rh],479
  mov ax,80h
  call rect
  mov word [rw],49
  mov word [rh],149
  mov word [ry],40
  xor bx,bx
.b: mov ax,bx
  imul ax,60
  add ax,80
  mov [rx],ax
  mov ax,bx
  call rect
  inc bx
  cmp bx,8
  jb .b
  call idle
  mov dx,82e8h
  mov ax,40
  call ao
  mov dx,86e8h
  mov ax,80
  call ao
  mov dx,8ae8h
  mov ax,260
  call ao
  mov dx,8ee8h
  mov ax,80
  call ao
  mov dx,96e8h
  mov ax,479
  call ao
  mov dx,0bee8h
  mov ax,149
  call ao
  mov dx,0bae8h
  mov ax,67h
  call ao
  mov dx,9ae8h
  mov ax,0c0b1h
  call ao
  call idle
  mov dx,0bae8h
  mov ax,27h
  call ao
  ret
rect: ; ax=colour
  push ax
  call idle
  pop ax
  mov dx,0a6e8h
  call ao
  mov dx,82e8h
  mov ax,[ry]
  call ao
  mov dx,86e8h
  mov ax,[rx]
  call ao
  mov dx,96e8h
  mov ax,[rw]
  call ao
  mov dx,0bee8h
  mov ax,[rh]
  call ao
  mov dx,9ae8h
  mov ax,40b1h
  call ao
  ret
tseq db 0,1, 1,1, 2,0fh, 3,0, 4,0eh, 0,3, 0ffh,0
tcrt db 38h,48h, 39h,0a5h, 11h,0
 db 0,5fh, 1,4fh, 2,50h, 3,82h, 4,54h, 5,80h, 6,0bh, 7,3eh, 8,0, 9,40h, 0ah,20h, 0bh,0, 0ch,0, 0dh,0
 db 10h,0eah, 11h,0ch, 12h,0dfh, 13h,50h, 14h,60h, 15h,0e7h, 16h,4, 17h,0abh, 18h,0ffh
 db 31h,8dh, 34h,0, 35h,0, 3ah,15h, 40h,1, 42h,0, 43h,0, 50h,40h, 51h,0, 54h,38h, 58h,0, 5dh,0, 5eh,0, 60h,0fh, 67h,0
 db 0ffh,0
tgr db 0,0, 1,0, 2,0, 3,0, 4,0, 5,40h, 6,5, 7,0fh, 8,0ffh, 0ffh,0
tat db 10h,41h, 11h,0, 12h,0fh, 13h,0, 14h,0
tacc dw 0bee8h,1000h, 0bee8h,2000h, 0bee8h,31dfh, 0bee8h,427fh, 0bee8h,0a000h, 0aae8h,0ffffh, 0aee8h,0ffffh, 0bae8h,27h, 0b6e8h,7
 dw 0
m3 db 'KEYS P BIOS PRINT  D DIRECT PRINT  R READ DISK  W WRITE  A AP2 S3  B PC-9801-85  M MELCO WSN  T TEXT',0
mm db 'MOUSE X=',0
my_ db ' Y=',0
mb db ' BUTTONS=',0
mi db ' IRQ13=',0
mk db 'KEY ',0
mp1 db 'BIOS PRINT INIT/LAST STATUS ',0
mp2 db 'DIRECT PRINT, BYTES ',0
mr db 'READ, GOOD SECTORS ',0
mr2 db ' BAD ',0
mw db 'WRITE/READ STATUS ',0
ms db 'S3 BOARD ID ',0
ms2 db ' CR30 ',0
ms3 db ' PCI ID ',0
pt1 db 'PC-98 printer through INT 1Ah: 0123456789',13,10,0
pt2 db 'PC-98 printer through port 40h: ABCDEF',13,10,12,0
align 2
mx dw 0
my dw 0
irqs dw 0
cnt dw 0
bad dw 0
last dw 0
lba dw 0
ix dw 0
rx dw 0
ry dw 0
rw dw 0
rh dw 0
pci dd 0
btn db 0
melco db 0
id db 0
chip db 0
times 8192-($-$$) db 0
