APP_NAME := nanoshell
SRCS     := nanoshell.c
LV_SURFACE := 1

NANOAPPS_ROOT ?= ../..
HB_APP_MK := $(NANOAPPS_ROOT)/sdk/hb_app.mk

ifeq ($(wildcard $(HB_APP_MK)),)
$(error NanoApps SDK not found; set NANOAPPS_ROOT to a NanoApps checkout)
endif

include $(HB_APP_MK)
