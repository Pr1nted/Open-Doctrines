/* RTEMS: the game's data, as one ustar archive inside the image. The build
 * makes it (tools/rtems/pack_data.py) and passes its path as OD_RTEMS_TAR;
 * init.c unpacks it into the in-memory file system at start. */
    .section .rodata.od_rtems_data, "a"
    .balign 512
    .global od_rtems_data
    .global od_rtems_data_end
od_rtems_data:
    .incbin OD_RTEMS_TAR
od_rtems_data_end:
    .section .note.GNU-stack, "", %progbits
