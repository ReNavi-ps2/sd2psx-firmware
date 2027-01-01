/* The four XMCMAN functions the exploit looks at, with the stack layout of the
 * boot ROM builds (own code, only the layout is shared):
 *
 *   - mcman_readpage ends with memcpy(ecc, spare, 16); its frame is 0x38 bytes
 *     and McReadPage starts 0x58 bytes after the return address of that call.
 *   - McReadPage has a 0x68 byte frame with $ra at 0x64 and does not use the
 *     argument slot of $a0 in the frame of its caller: stage1 keeps a word there.
 *   - the cluster reader keeps the page index in $s0 and the cache descriptor in $s1.
 *   - mcman_initcache starts with the constants stage2 searches for, followed by
 *     the addresses of the descriptor table and of the cache buffers.
 */
	.set noreorder
	.set nomacro
	.text

	.globl mcman_readpage
mcman_readpage:		/* (port, slot, page, buf, ecc) */
	addiu	$sp, $sp, -0x38
	sw	$ra, 0x34($sp)
	lui	$t0, %hi(og_spare)
	addiu	$t0, $t0, %lo(og_spare)
	jal	og_readpage
	sw	$t0, 0x10($sp)
	bnez	$v0, 1f
	lui	$a1, %hi(og_spare)
	addiu	$a1, $a1, %lo(og_spare)
	lw	$a0, 0x48($sp)
	jal	memcpy
	addiu	$a2, $zero, 16
after_memcpy:
	move	$v0, $zero
1:	lw	$ra, 0x34($sp)
	nop
	jr	$ra
	addiu	$sp, $sp, 0x38
	.space	0x58 - (. - after_memcpy)

	.globl McReadPage
McReadPage:		/* (port, slot, page, buf) */
	addiu	$sp, $sp, -0x68
	sw	$ra, 0x64($sp)
	sw	$s0, 0x50($sp)
	sw	$a0, 0x38($sp)
	sw	$a1, 0x3c($sp)
	sw	$a2, 0x40($sp)
	sw	$a3, 0x44($sp)
	move	$s0, $zero
2:	lw	$a0, 0x38($sp)
	lw	$a1, 0x3c($sp)
	lw	$a2, 0x40($sp)
	lw	$a3, 0x44($sp)
	addiu	$t0, $sp, 0x18
	jal	mcman_readpage
	sw	$t0, 0x10($sp)
	lw	$a0, 0x38($sp)
	lw	$a1, 0x3c($sp)
	lw	$a2, 0x44($sp)
	bnez	$v0, 3f
	addiu	$a3, $sp, 0x18
	jal	og_check_page
	sw	$s0, 0x10($sp)
	bnez	$v0, 4f
	move	$v0, $zero
3:	addiu	$s0, $s0, 1
	slti	$t0, $s0, 5
	bnez	$t0, 2b
	nop
	addiu	$v0, $zero, -1
4:	lw	$ra, 0x64($sp)
	lw	$s0, 0x50($sp)
	jr	$ra
	addiu	$sp, $sp, 0x68

	.globl og_read_pages
og_read_pages:		/* (port, slot, page, descriptor, count) */
	addiu	$sp, $sp, -0x30
	sw	$ra, 0x2c($sp)
	sw	$s0, 0x10($sp)
	sw	$s1, 0x14($sp)
	sw	$s2, 0x18($sp)
	sw	$s3, 0x1c($sp)
	sw	$s4, 0x20($sp)
	sw	$s5, 0x24($sp)
	lw	$s5, 0x40($sp)
	move	$s0, $zero
	move	$s1, $a3
	move	$s2, $a0
	move	$s3, $a1
	move	$s4, $a2
5:	lw	$t0, 4($s1)
	sll	$t1, $s0, 9
	move	$a0, $s2
	move	$a1, $s3
	addu	$a3, $t0, $t1
	jal	McReadPage
	addu	$a2, $s4, $s0
	bnez	$v0, 6f
	addiu	$s0, $s0, 1
	bne	$s0, $s5, 5b
	nop
6:	lw	$ra, 0x2c($sp)
	lw	$s0, 0x10($sp)
	lw	$s1, 0x14($sp)
	lw	$s2, 0x18($sp)
	lw	$s3, 0x1c($sp)
	lw	$s4, 0x20($sp)
	lw	$s5, 0x24($sp)
	jr	$ra
	addiu	$sp, $sp, 0x30

	.globl mcman_initcache
mcman_initcache:
	addiu	$t1, $zero, -1
	addiu	$t0, $zero, 35
	lui	$a3, %hi(mcman_entrycache)
	addiu	$a3, $a3, %lo(mcman_entrycache)
	lui	$a2, %hi(mcman_cachebuf)
	addiu	$a2, $a2, %lo(mcman_cachebuf)
	j	og_initcache
	nop

	.bss
	.balign	16
	.globl mcman_cachebuf
mcman_cachebuf:
	.space	36 * 1024
	.globl mcman_entrycache
mcman_entrycache:	/* directly after the buffers, as in the boot ROM */
	.space	36 * 16
og_spare:
	.space	32
