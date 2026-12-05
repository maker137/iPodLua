APP_NAME := nanoshell
LUA_SRCS := \
	lua/lapi.c \
	lua/lcode.c \
	lua/lctype.c \
	lua/ldebug.c \
	lua/ldo.c \
	lua/ldump.c \
	lua/lfunc.c \
	lua/lgc.c \
	lua/llex.c \
	lua/lmem.c \
	lua/lobject.c \
	lua/lopcodes.c \
	lua/lparser.c \
	lua/lstate.c \
	lua/lstring.c \
	lua/ltable.c \
	lua/ltm.c \
	lua/lundump.c \
	lua/lvm.c \
	lua/lzio.c \
	lua/lauxlib.c \
	lua/lbaselib.c \
	lua/lcorolib.c \
	lua/lmathlib.c \
	lua/lstrlib.c \
	lua/ltablib.c \
	lua/lutf8lib.c \
	lua/nano_lua_port.c
SRCS     := nanoshell.c $(LUA_SRCS)
LV_SURFACE := 1
EXTRA_CFLAGS += -Ilua -include lua/nano_lua_port.h

NANOAPPS_ROOT ?= ../..
HB_APP_MK := $(NANOAPPS_ROOT)/sdk/hb_app.mk

ifeq ($(wildcard $(HB_APP_MK)),)
$(error NanoApps SDK not found; set NANOAPPS_ROOT to a NanoApps checkout)
endif

include $(HB_APP_MK)

LDLIBS := -lm -lc -lnosys $(LDLIBS) -lsupc++
