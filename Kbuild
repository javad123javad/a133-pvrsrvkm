include $(src)/pvrsrvkm.mk
obj-m += pvrsrvkm.o
ccflags-y += -DPVRSRV_FORCE_SLOWER_VMAP_ON_64BIT_BUILDS -I$(src)/compat -include $(src)/compat/pvr_compat.h -include $(src)/config_kernel.h -I$(srctree)/include/drm -I$(src) -I$(src)/km -I$(src)/system -D__linux__ -Wno-error
