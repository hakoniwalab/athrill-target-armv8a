/* RAM: where the board's memory starts (build_in_image.sh). The kernel is at a multiple of 2 MiB. */
ENTRY(_firmware)
PHDRS
{
	pen PT_LOAD FLAGS(7);
	boot PT_LOAD FLAGS(5);
	kernel PT_LOAD FLAGS(7);
	rootfs PT_LOAD FLAGS(4);
}
SECTIONS
{
	. = RAM;
	.pen : { *(.pen) } :pen
	. = RAM + 0x80000;
	.boot : { *(.text.entry) *(.boot) } :boot
	.devicetree : ALIGN(8) { *(.devicetree) } :boot
	. = RAM + 0x200000;
	.kernel : { *(.kernel) } :kernel
	. = RAM + 0x8000000;
	.rootfs : { *(.rootfs) } :rootfs
}
