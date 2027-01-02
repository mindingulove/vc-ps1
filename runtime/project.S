/* Transform and project an indexed vertex array with the PS1 GTE. */
.set noreorder
.text
/* LLVM does not expose the R3000A COP2 control transfers as mnemonics. */
.macro gte_write rt, rd
    .word (0x48c00000 | (\rt << 16) | (\rd << 11))
.endm
.globl setup_lens
setup_lens:
    gte_write 4,26
    gte_write 5,24
    jr $ra
    gte_write 6,25
.globl configure_view
configure_view:
    lw $t0,0($a0)
    lw $t1,4($a0)
    lw $t2,8($a0)
    lw $t3,12($a0)
    lw $t4,16($a0)
    gte_write 8,0
    gte_write 9,1
    gte_write 10,2
    gte_write 11,3
    gte_write 12,4
    lw $t0,20($a0)
    lw $t1,24($a0)
    lw $t2,28($a0)
    gte_write 8,5
    gte_write 9,6
    jr $ra
    gte_write 10,7

.globl project
project:
    blez $a2,3f
    nop
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    addiu $a0,8
    nop
    .word 0x4a180001 /* RTPS */
1:
    .word 0x48087000 /* SXY2 */
    .word 0x4809d800 /* signed MAC3 */
    .word 0x480a4800 /* IR1 */
    .word 0x480b5000 /* IR2 */
    addiu $a2,-1
    beqz $a2,2f
    nop
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    addiu $a0,8
    addiu $a1,16
    .word 0x4a180001
    /* Store the preceding result while the GTE transforms the next point. */
    sw $t0,-16($a1)
    sw $t1,-12($a1)
    sh $t2,-8($a1)
    b 1b
    sh $t3,-6($a1)
2:
    sw $t0,0($a1)
    sw $t1,4($a1)
    sh $t2,8($a1)
    sh $t3,10($a1)
3:
    jr $ra
    nop

/* RTPT transforms three independent vertices. SZ is sufficient for batches
 * wholly in front of the near plane. Callers reproject clipped batches. */
.globl project_batch
project_batch:
    slti $t0,$a2,3
    bnez $t0,2f
    nop
1:
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    lwc2 $2,8($a0)
    lwc2 $3,12($a0)
    lwc2 $4,16($a0)
    lwc2 $5,20($a0)
    addiu $a0,24
    addiu $a2,-3
    .word 0x4a280030
    swc2 $12,0($a1)
    swc2 $13,16($a1)
    swc2 $14,32($a1)
    swc2 $17,4($a1)
    swc2 $18,20($a1)
    swc2 $19,36($a1)
    slti $t0,$a2,3
    beqz $t0,1b
    addiu $a1,48
2:
    bnez $a2,project
    nop
    jr $ra
    nop

/* Classify the preceding GTE result while the next transform executes.
 * a3 points to the horizontal and vertical outcode tables in scratchpad. */
.macro store_clip xy, offset
    srl $t4,\xy,4
    srl $t5,\xy,20
    andi $t4,127
    andi $t5,127
    addu $t4,$a3,$t4
    addu $t5,$a3,$t5
    lbu $t4,0($t4)
    lbu $t5,128($t5)
    sw \xy,\offset($a1)
    or $t4,$t4,$t5
    sw $t4,(\offset+12)($a1)
.endm

.globl project_classified
project_classified:
    blez $a2,3f
    nop
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    addiu $a0,8
    nop
    .word 0x4a180001
1:
    .word 0x48087000
    .word 0x4809d800
    .word 0x480a4800
    .word 0x480b5000
    addiu $a2,-1
    beqz $a2,2f
    nop
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    addiu $a0,8
    nop
    .word 0x4a180001
    store_clip $t0,0
    sw $t1,4($a1)
    sh $t2,8($a1)
    sh $t3,10($a1)
    b 1b
    addiu $a1,16
2:
    store_clip $t0,0
    sw $t1,4($a1)
    sh $t2,8($a1)
    sh $t3,10($a1)
3:
    jr $ra
    nop

.globl project_batch_classified
project_batch_classified:
    slti $t0,$a2,3
    bnez $t0,project_classified
    nop
1:
    lwc2 $0,0($a0)
    lwc2 $1,4($a0)
    lwc2 $2,8($a0)
    lwc2 $3,12($a0)
    lwc2 $4,16($a0)
    lwc2 $5,20($a0)
    addiu $a0,24
    addiu $a2,-3
    .word 0x4a280030
    .word 0x48086000
    .word 0x48096800
    .word 0x480a7000
    swc2 $17,4($a1)
    swc2 $18,20($a1)
    swc2 $19,36($a1)
    store_clip $t0,0
    store_clip $t1,16
    store_clip $t2,32
    slti $t0,$a2,3
    beqz $t0,1b
    addiu $a1,48
    b project_classified
    nop

/* The SDK's bytewise libc routines also serve streamed geometry and cached
 * ordering tables. Use aligned RAM transfers for their long spans. */
.globl __wrap_memcpy
__wrap_memcpy:
    move $v0,$a0
    sltiu $t0,$a2,16
    bnez $t0,4f
    nop
1:
    andi $t0,$a0,3
    beqz $t0,2f
    nop
    lbu $t2,0($a1)
    addiu $a1,1
    sb $t2,0($a0)
    addiu $a2,-1
    b 1b
    addiu $a0,1
2:
    sltiu $t0,$a2,16
    bnez $t0,4f
    andi $t1,$a1,3
    bnez $t1,7f
    nop
3:
    lw $t0,0($a1)
    lw $t1,4($a1)
    lw $t2,8($a1)
    lw $t3,12($a1)
    addiu $a2,-16
    sw $t0,0($a0)
    sw $t1,4($a0)
    sw $t2,8($a0)
    sw $t3,12($a0)
    sltiu $t0,$a2,16
    addiu $a1,16
    beqz $t0,3b
    addiu $a0,16
4:
    beqz $a2,6f
    nop
5:
    lbu $t0,0($a1)
    addiu $a1,1
    sb $t0,0($a0)
    addiu $a2,-1
    bnez $a2,5b
    addiu $a0,1
6:
    jr $ra
    nop

/* LWL/LWR assemble little-endian source words when only the destination
 * is aligned. Interleave independent registers to cover the load delays. */
7:
    lwl $t0,3($a1)
    lwl $t1,7($a1)
    lwl $t2,11($a1)
    lwl $t3,15($a1)
    lwr $t0,0($a1)
    lwr $t1,4($a1)
    lwr $t2,8($a1)
    lwr $t3,12($a1)
    addiu $a2,-16
    sw $t0,0($a0)
    sw $t1,4($a0)
    sw $t2,8($a0)
    sw $t3,12($a0)
    sltiu $t0,$a2,16
    addiu $a1,16
    beqz $t0,7b
    addiu $a0,16
    b 4b
    nop
