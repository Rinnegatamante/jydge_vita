#ifndef __CONFIG_H__
#define __CONFIG_H__

#define DEBUG

#define LOAD_ADDRESS 0xA8000000

#define MEMORY_SCELIBC_MB 2
#define MEMORY_NEWLIB_MB 200
#define MEMORY_VITAGL_THRESHOLD_MB 24

#define DATA_PATH "ux0:data/jydge"
#define SO_PATH DATA_PATH "/" "libnative-activity.so"
#define OBB_PATH DATA_PATH "/" "main.obb"

#define SCREEN_W 960
#define SCREEN_H 544

#endif
