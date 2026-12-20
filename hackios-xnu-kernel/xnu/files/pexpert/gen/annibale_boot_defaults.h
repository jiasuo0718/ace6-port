#ifndef _ANNIBALE_BOOT_DEFAULTS_H
#define _ANNIBALE_BOOT_DEFAULTS_H

/*
 * Boot-args for the finished features on the Ace 6 (PLQ110) payload. PE_parse_boot_argn() and
 * PE_parse_boot_arg_str() (pexpert/gen/bootargs.c) take an argument from here when the command
 * line does not name it, so a value on the command line always wins. boot_defaults=0 on the
 * command line turns this list off.
 *
 * Values follow the Ace 6 command line (plq110_standalone_base.py / k90_mu_package.py); the one
 * argument it did not spell out is ufs_native_auto_hibern8=2, which the desktop profile has used.
 */
#define ANNIBALE_BOOT_DEFAULTS \
	"small_cores_after=0 " \
	"adreno8=23 adreno8_pause=0 adreno8_fine=0 adreno8_watch=0 adreno8_keep=1 adreno8_return=0 " \
	"adreno8_speed=14 adreno8_secure_preflight=4 gpu_log=0 " \
	"touchscreen=1 touch_lat=0 ace6_buttons=1 " \
	"metal=1 cpufreq=1 gpu_coherent=1 " \
	"fbwidth=1320 fbheight=2868 fbpitch=460 fb_threads=2 fb_flip=2 fb_beat=0 fb_hz=120 fb_ca_hz=120 " \
	"pcie_power=1 pcie_sleep_clock=board pcie_bdf=bdwlang.elf pcie_smps_hpm=1 pcie_bt_en=1 " \
	"pcie_aop_pdc=1 pcie_rddm=1 wifi_mlo=1 wifi_station=1 " \
	"ufs_native_auto_hibern8=2 " \
	"bt=4"

#endif /* _ANNIBALE_BOOT_DEFAULTS_H */
