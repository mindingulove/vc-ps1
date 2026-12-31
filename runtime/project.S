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
    addiu $a1,12
    .word 0x4a180001
    /* Store the preceding result while the GTE transforms the next point. */
    sw $t0,-12($a1)
    sw $t1,-8($a1)
    sh $t2,-4($a1)
    b 1b
    sh $t3,-2($a1)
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
    swc2 $13,12($a1)
    swc2 $14,24($a1)
    swc2 $17,4($a1)
    swc2 $18,16($a1)
    swc2 $19,28($a1)
    slti $t0,$a2,3
    beqz $t0,1b
    addiu $a1,36
2:
    bnez $a2,project
    nop
    jr $ra
    nop
