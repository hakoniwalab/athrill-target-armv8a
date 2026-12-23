/* RAM of QEMU's `virt` machine; the kernel starts at a multiple of 2 MiB. */
ENTRY(_start)
PHDRS
{
	boot PT_LOAD FLAGS(5);
	kernel PT_LOAD FLAGS(7);
	rootfs PT_LOAD FLAGS(4);
}
SECTIONS
{
	. = 0x40080000;
	.boot : { *(.boot) } :boot
	.devicetree : ALIGN(8) { *(.devicetree) } :boot
	. = 0x40200000;
	.kernel : { *(.kernel) } :kernel
	. = 0x48000000;
	.rootfs : { *(.rootfs) } :rootfs
}
