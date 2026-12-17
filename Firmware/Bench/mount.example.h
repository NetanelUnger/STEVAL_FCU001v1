/* Synthetic board ID used by the native tests. For a measured installation,
 * copy to private/mount.h and replace all three definitions. Without that
 * file the firmware uses the board axes and still auto-levels on arming.
 * See bench.c for the two ID fields. Gravity is raw orientation-3 X,Y,Z
 * in mg with the frame level, before rotation or manual trim. */
#define FCU_MOUNT_BOARD 0x12345678u
#define FCU_MOUNT_SUFFIX 0x42
#define FCU_MOUNT_MG 33,66,1023
