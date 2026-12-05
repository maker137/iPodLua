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
EXTRA_CFLAGS += -Ilua -include lua/nano_lua_port.h \
	-DLUA_USE_NANO_SNPRINTF

WORD_RELOC_RUNTIME_DIR ?=
ifneq ($(strip $(WORD_RELOC_RUNTIME_DIR)),)
EXTRA_CFLAGS += -mword-relocations
endif

NANOAPPS_ROOT ?= ../..
HB_APP_MK := $(NANOAPPS_ROOT)/sdk/hb_app.mk

ifeq ($(wildcard $(HB_APP_MK)),)
$(error NanoApps SDK not found; set NANOAPPS_ROOT to a NanoApps checkout)
endif

include $(HB_APP_MK)

SDK_LDLIBS := $(LDLIBS)
ifeq ($(strip $(WORD_RELOC_RUNTIME_DIR)),)
LDLIBS := -lm -Wl,--start-group -lc -lnosys $(SDK_LDLIBS) \
	-Wl,-u,__cxa_begin_cleanup -Wl,-u,__cxa_call_unexpected \
	-Wl,-u,__cxa_type_match -lsupc++ -Wl,--end-group
else
WORD_RELOC_RUNTIME_LIBS := $(addprefix $(WORD_RELOC_RUNTIME_DIR)/, \
	libc.a libm.a libnosys.a libsupc++.a libgcc.a)
MISSING_WORD_RELOC_RUNTIME_LIBS := $(filter-out \
	$(wildcard $(WORD_RELOC_RUNTIME_LIBS)), $(WORD_RELOC_RUNTIME_LIBS))
ifneq ($(strip $(MISSING_WORD_RELOC_RUNTIME_LIBS)),)
$(error Missing word-relocation runtime libraries: $(MISSING_WORD_RELOC_RUNTIME_LIBS))
endif

LDLIBS := -Wl,--start-group \
	$(WORD_RELOC_RUNTIME_DIR)/libm.a \
	$(WORD_RELOC_RUNTIME_DIR)/libc.a \
	$(WORD_RELOC_RUNTIME_DIR)/libnosys.a \
	-Wl,-u,__cxa_begin_cleanup -Wl,-u,__cxa_call_unexpected \
	-Wl,-u,__cxa_type_match \
	$(WORD_RELOC_RUNTIME_DIR)/libsupc++.a \
	$(WORD_RELOC_RUNTIME_DIR)/libgcc.a \
	-Wl,--end-group
endif
