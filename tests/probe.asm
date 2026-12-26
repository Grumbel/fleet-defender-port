; SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
; SPDX-License-Identifier: GPL-3.0-or-later

bits 16
org 100h

; Exercise DOS and EMS from a real-mode COM program, including the
; simultaneous mappings and resize used across the launcher and flight.
%macro ems 1
    mov ax, %1
    int 67h
    test ah, ah
    jnz fail
%endmacro

    mov ah, 52h
    int 21h
    mov es, [es:bx-2]
    cmp byte [es:0], 'M'
    jne fail

    mov ax, 1500h
    int 2fh
    cmp bx, 1
    jne fail
    cmp cx, 3
    jne fail

    ems 4100h
    mov es, bx
    mov bx, 2
    ems 4300h
    mov si, slots
    mov cx, 3
    ems 5000h
    mov word [es:0], 1234h
    mov word [es:4000h], 5678h
    cmp word [es:8000h], 1234h
    jne fail
    mov [move_handle], dx
    mov [move_segment], ds
    mov si, transfer
    ems 5701h
    cmp word [es:3fffh], 0bbaah
    jne fail
    cmp word [buffer+1], 5678h
    jne fail
    ems 5700h
    cmp word [es:4000h], 5678h
    jne fail
    ems 4700h
    mov bx, 1
    ems 4400h
    cmp word [es:0], 5678h
    jne fail
    ems 4800h
    mov bx, 4
    ems 5100h
    cmp word [es:0], 1234h
    jne fail
    mov bx, 1
    ems 5100h
    mov ax, 4400h
    int 67h
    cmp ah, 8ah
    jne fail
    ems 4500h
    ems 4200h
    cmp bx, dx
    jne fail

    mov ax, 13h
    int 10h
    push cs
    pop es
    mov ax, 0ch
    mov cx, 3
    mov dx, mouse
    int 33h
    ; The mouse interrupt arrives while polling vertical retrace.
    mov bx, 1234h
    mov dx, 03dah
.retrace:
    in al, dx
    test al, 8
    jz .retrace
    mov ax, 0a000h
    mov es, ax
    mov byte [es:0], 42
.wait:
    cmp byte [seen], 0
    je .wait
    cmp bx, 1234h
    jne fail
    cmp byte [seen], 3
    jne fail
    mov ax, 4c00h
    int 21h
fail:
    mov ax, 4c01h
    int 21h

mouse:
    mov [cs:seen], al
    xor bx, bx
    retf

seen: db 0
slots: dw 0,0, 1,1, 0,2
buffer: db 0aah,0bbh,0cch
transfer:
    dd 3
    db 0
    dw 0,buffer
move_segment: dw 0
    db 1
move_handle: dw 0
    dw 3fffh,0
