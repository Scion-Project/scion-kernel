# Boot-arguments

Made by `tools/boot-args.py --markdown`; CI fails if it is out of date with the source (`tools/boot-args.py --check`).

Every argument that the kernel, the loader or user space of this port reads, and which file reads it. **1159 arguments**: 1038 read by the kernel, 26 by the loader, 122 by user space (one is read in more than one place).

This is a catalogue of what exists and who reads it, not a manual. What an argument means is in the head of the file that reads it. The stable switches have a symbol in the configuration (`tools/hakios-config.py help SYMBOL`, `docs/configs.md`); the rest are the knobs of bring-up (a driver's steps, pauses, traces, test modes) and can change with the driver. Any of them can be given in a configuration with `CONFIG_BOOTARGS="name=value ..."`, which checks that each name is in this list. What the arguments of the two Metal paths do: [Metal on the Adreno](reference/metal.md#boot-arguments).

Layers: **K** the kernel, **L** the loader, **U** user space (through `sysctl kern.bootargs`).

## GPU and display (124)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `adreno` | K | `hakios.adreno.c` | `CONFIG_ADRENO` |  |
| `adreno_blind` | K | `hakios.adreno.c` | `CONFIG_ADRENO_BLIND` |  |
| `adreno_dirty` | K | `hakios.adreno.c` | `CONFIG_ADRENO_DIRTY` |  |
| `adreno_fine` | K | `hakios.adreno.c` | `CONFIG_ADRENO_FINE` |  |
| `adreno_keep` | K | `hakios.adreno.c` | `CONFIG_ADRENO_KEEP` |  |
| `adreno_only` | K | `hakios.adreno.c` | `CONFIG_ADRENO_ONLY` |  |
| `adreno_pause` | K | `hakios.adreno.c` | `CONFIG_ADRENO_PAUSE` |  |
| `adreno_return` | K | `hakios.adreno.c` | `CONFIG_ADRENO_RETURN` |  |
| `adreno_skip` | K | `hakios.adreno.c` | `CONFIG_ADRENO_SKIP` |  |
| `adreno_speed` | K | `hakios.adreno.c` | `CONFIG_ADRENO_SPEED` |  |
| `adreno_stream1` | K | `hakios.adreno.c` | `CONFIG_ADRENO_STREAM1` |  |
| `adreno_watch` | K | `hakios.adreno.c` | `CONFIG_ADRENO_WATCH` |  |
| `backlight` | K | `SweetBacklight.cpp`, `hakios.backlight.cpp` | `CONFIG_BACKLIGHT` |  |
| `display_probe` | K | `hakios.adreno.c` | `CONFIG_DISPLAY_PROBE` |  |
| `fb_beam` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_BEAM` |  |
| `fb_beat` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_BEAT` |  |
| `fb_ca_hz` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_CA_HZ` |  |
| `fb_diff` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_DIFF` |  |
| `fb_dpp` | K | `(patch)`, `MiniIOMobileFramebuffer.cpp`, `starlte_warm.c` | `CONFIG_FB_DPP` |  |
| `fb_filter` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_FILTER` |  |
| `fb_flip` | K | `(patch)`, `MiniIOMobileFramebuffer.cpp`, `starlte_warm.c` | `CONFIG_FB_FLIP` |  |
| `fb_hz` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_HZ` |  |
| `fb_intf` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_INTF` |  |
| `fb_measure` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_MEASURE` |  |
| `fb_native` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_NATIVE` |  |
| `fb_pri` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_PRI` |  |
| `fb_queue` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_QUEUE` |  |
| `fb_rt` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_RT` |  |
| `fb_rt_us` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_RT_US` |  |
| `fb_swapwait` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_SWAPWAIT` |  |
| `fb_tcoal` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_TCOAL` |  |
| `fb_threads` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_THREADS` |  |
| `fb_zc` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_ZC` |  |
| `fb_zc_hold` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FB_ZC_HOLD` |  |
| `fbheight` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FBHEIGHT` |  |
| `fbscale` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FBSCALE` |  |
| `fbsubtype` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FBSUBTYPE` |  |
| `fbtrace` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_FBTRACE` |  |
| `fbwidth` | KU | `MiniIOMobileFramebuffer.cpp`, `inject_sb.c` | `CONFIG_FBWIDTH` |  |
| `fps_log` | K | `MiniIOMobileFramebuffer.cpp`, `hakios.ufs.c` | `CONFIG_FPS_LOG` |  |
| `glblit` | U | `eagl.c` | `CONFIG_GLBLIT` |  |
| `glcensus` | U | `eagl.c` | `CONFIG_GLCENSUS` |  |
| `glcopy` | U | `eagl.c` | `CONFIG_GLCOPY` |  |
| `glenv` | U | `eagl.c` | `CONFIG_GLENV` |  |
| `glerrors` | U | `eagl.c` | `CONFIG_GLERRORS` |  |
| `glfetch` | U | `eagl.c` | `CONFIG_GLFETCH` |  |
| `glframes` | U | `eagl.c` | `CONFIG_GLFRAMES` |  |
| `glg72` | U | `eagl.c` | `CONFIG_GLG72` |  |
| `glgroup` | U | `eagl.c` | `CONFIG_GLGROUP` |  |
| `glimport` | KU | `eagl.c`, `hakios.mali.cpp` | `CONFIG_GLIMPORT` |  |
| `glnumbers` | U | `eagl.c` | `CONFIG_GLNUMBERS` |  |
| `glpace` | U | `eagl.c` | `CONFIG_GLPACE` |  |
| `glplain` | U | `eagl.c` | `CONFIG_GLPLAIN` |  |
| `glprecision` | U | `eagl.c` | `CONFIG_GLPRECISION` |  |
| `glprof` | U | `eagl.c` | `CONFIG_GLPROF` |  |
| `glshaders` | U | `eagl.c` | `CONFIG_GLSHADERS` |  |
| `glshow` | U | `eagl.c` | `CONFIG_GLSHOW` |  |
| `glshow_part` | U | `eagl.c` | `CONFIG_GLSHOW_PART` |  |
| `glshow_zoom` | U | `eagl.c` | `CONFIG_GLSHOW_ZOOM` |  |
| `glskip` | U | `eagl.c` | `CONFIG_GLSKIP` |  |
| `glslow` | U | `eagl.c` | `CONFIG_GLSLOW` |  |
| `glstill` | U | `eagl.c` | `CONFIG_GLSTILL` |  |
| `glsurfaces` | U | `eagl.c` | `CONFIG_GLSURFACES` |  |
| `glsurfaces_mb` | U | `eagl.c` | `CONFIG_GLSURFACES_MB` |  |
| `glsync` | U | `eagl.c` | `CONFIG_GLSYNC` |  |
| `gltrace` | U | `eagl.c` | `CONFIG_GLTRACE` |  |
| `gltrace_at` | U | `eagl.c` | `CONFIG_GLTRACE_AT` |  |
| `gltrace_corners` | U | `eagl.c` | `CONFIG_GLTRACE_CORNERS` |  |
| `gltrace_draws` | U | `eagl.c` | `CONFIG_GLTRACE_DRAWS` |  |
| `gltrace_frames` | U | `eagl.c` | `CONFIG_GLTRACE_FRAMES` |  |
| `gltrace_function` | U | `eagl.c` | `CONFIG_GLTRACE_FUNCTION` |  |
| `gltrace_lit` | U | `eagl.c` | `CONFIG_GLTRACE_LIT` |  |
| `gltrace_look` | U | `eagl.c` | `CONFIG_GLTRACE_LOOK` |  |
| `gltrace_place` | U | `eagl.c` | `CONFIG_GLTRACE_PLACE` |  |
| `gltrace_shaders` | U | `eagl.c` | `CONFIG_GLTRACE_SHADERS` |  |
| `gltrace_uniforms` | U | `eagl.c` | `CONFIG_GLTRACE_UNIFORMS` |  |
| `glwait` | U | `eagl.c` | `CONFIG_GLWAIT` |  |
| `gpu` | K | `hakios.adreno.c` | `CONFIG_GPU` |  |
| `gpu_cached` | K | `hakios.gpu.cpp` | `CONFIG_GPU_CACHED` |  |
| `gpu_exact` | K | `hakios.adreno.c` | `CONFIG_GPU_EXACT` |  |
| `gpu_keep` | K | `hakios.gpu.cpp` | `CONFIG_GPU_KEEP` |  |
| `gpu_log` | K | `hakios.adreno.c` | `CONFIG_GPU_LOG` |  |
| `gpu_recover` | K | `hakios.adreno.c` | `CONFIG_GPU_RECOVER` |  |
| `gpu_va` | K | `hakios.adreno.c` | `CONFIG_GPU_VA` |  |
| `hakios_kver` | K | `MiniIOMobileFramebuffer.cpp`, `hakios.version.c` |  | the loader (from the payload's kernel.ver) |
| `mali` | K | `hakios.mali.c` | `CONFIG_MALI` |  |
| `mali_acpm` | K | `hakios.mali.c` | `CONFIG_MALI_ACPM` |  |
| `mali_dvs` | K | `(patch)`, `hakios.mali.c` | `CONFIG_MALI_DVS` |  |
| `mali_dvs_floor` | K | `hakios.mali.c` | `CONFIG_MALI_DVS_FLOOR` |  |
| `mali_dvs_margin` | K | `hakios.mali.c` | `CONFIG_MALI_DVS_MARGIN` |  |
| `mali_fastmap` | K | `hakios.mali.c` | `CONFIG_MALI_FASTMAP` |  |
| `mali_flush` | K | `hakios.mali.cpp` | `CONFIG_MALI_FLUSH` |  |
| `mali_flushred` | K | `hakios.mali.c` | `CONFIG_MALI_FLUSHRED` |  |
| `mali_gov` | K | `hakios.mali.c` | `CONFIG_MALI_GOV` |  |
| `mali_gov_frame` | K | `hakios.mali.c` | `CONFIG_MALI_GOV_FRAME` |  |
| `mali_idle_off` | K | `hakios.mali.c` | `CONFIG_MALI_IDLE_OFF` |  |
| `mali_irq` | K | `hakios.mali.c` | `CONFIG_MALI_IRQ` |  |
| `mali_irq_us` | K | `hakios.mali.c` | `CONFIG_MALI_IRQ_US` |  |
| `mali_max` | K | `hakios.mali.c` | `CONFIG_MALI_MAX` |  |
| `mali_mhz` | K | `hakios.mali.c` | `CONFIG_MALI_MHZ` |  |
| `mali_nap_us` | K | `hakios.mali.c` | `CONFIG_MALI_NAP_US` |  |
| `mali_pll` | K | `hakios.mali.c` | `CONFIG_MALI_PLL` |  |
| `mali_spin_us` | K | `hakios.mali.c` | `CONFIG_MALI_SPIN_US` |  |
| `mali_stop` | K | `hakios.mali.c` | `CONFIG_MALI_STOP` |  |
| `mali_trace` | K | `hakios.mali.c` | `CONFIG_MALI_TRACE` |  |
| `metal` | KU | `HakiosMetal.m`, `MiniIOMobileFramebuffer.cpp`, `hakios_metal_shown.c`, `inject_sb.c` | `CONFIG_METAL` |  |
| `panel` | K | `(patch)`, `hakios.s6e3ha8.c` | `CONFIG_PANEL` |  |
| `panel_brightness` | K | `hakios.s6e3ha8.c` | `CONFIG_PANEL_BRIGHTNESS` |  |
| `panel_gamma` | K | `hakios.s6e3ha8.c` | `CONFIG_PANEL_GAMMA` |  |
| `panel_gamma_log` | K | `hakios.s6e3ha8.c` | `CONFIG_PANEL_GAMMA_LOG` |  |
| `panel_sleep` | K | `GenericARMPE.cpp`, `hakios.s6e3ha8.c` | `CONFIG_PANEL_SLEEP` |  |
| `panel_write` | K | `hakios.s6e3ha8.c` | `CONFIG_PANEL_WRITE` |  |
| `rec_mb` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_REC_MB` |  |
| `rec_ring` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_REC_RING` |  |
| `rec_secs` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_REC_SECS` |  |
| `rec_start` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_REC_START` |  |
| `rec_step` | K | `MiniIOMobileFramebuffer.cpp` | `CONFIG_REC_STEP` |  |
| `scfb.addr` | K | `MiniIOMobileFramebuffer.cpp`, `hakios.scfb_battery.c` | `CONFIG_SCFB_ADDR` |  |
| `surf_clear` | K | `MiniIOSurface.cpp` | `CONFIG_SURF_CLEAR` |  |
| `surf_wrap` | K | `MiniIOSurface.cpp` | `CONFIG_SURF_WRAP` |  |
| `surftrace` | K | `MiniIOSurface.cpp` | `CONFIG_SURFTRACE` |  |
| `surftrace_of` | K | `MiniIOSurface.cpp` | `CONFIG_SURFTRACE_OF` |  |
| `touch_lat` | KU | `HakiosMetalCA.m`, `MiniIOMobileFramebuffer.cpp`, `eagl.c`, `hakios.goodix.c`, `hakios.gpu.cpp`, `hakios.input.c`, `inject.c`, `inject_sb.c` | `CONFIG_TOUCH_LAT` |  |
| `vblur` | U | `eagl.c` | `CONFIG_VBLUR` |  |

## Security stand-ins (6)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `aks` | K | `SweetKeyStoreBoard.cpp` | `CONFIG_AKS` |  |
| `aks-keybag` | K | `NativeKeyStoreEvents.cpp`, `SweetKeyStoreBoard.cpp` | `CONFIG_AKS_KEYBAG` |  |
| `aks-refkey` | K | `NativeKeyStoreEvents.cpp`, `SweetKeyStoreBoard.cpp` | `CONFIG_AKS_REFKEY` |  |
| `passcode-reset` | K | `NativeKeyStoreEvents.cpp`, `SweetKeyStoreBoard.cpp` | `CONFIG_AKS_PASSCODE_RESET` |  |
| `privs` | K | `kern_minimac.c` | `CONFIG_PRIVS` |  |
| `security` | K | `kern_minimac.c` | `CONFIG_SECURITY` |  |

## Wi-Fi (54)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `brcmfmac` | K | `hakios.bcm4361_bt.c`, `hakios.brcmfmac.c`, `lx_brcmf.c`, `starlte_wifi.c` | `CONFIG_BRCMFMAC` |  |
| `brcmfmac_debug` | K | `lx_brcmf.c` | `CONFIG_BRCMFMAC_DEBUG` |  |
| `brcmfmac_poll` | K | `lx_pci.c` | `CONFIG_BRCMFMAC_POLL` |  |
| `brcmfmac_poll_dark_ms` | K | `lx_pci.c` | `CONFIG_BRCMFMAC_POLL_DARK_MS` |  |
| `brcmfmac_poll_fixed` | K | `lx_pci.c` | `CONFIG_BRCMFMAC_POLL_FIXED` |  |
| `brcmfmac_poll_idle_ms` | K | `lx_pci.c` | `CONFIG_BRCMFMAC_POLL_IDLE_MS` |  |
| `brcmfmac_poll_ms` | K | `lx_pci.c` | `CONFIG_BRCMFMAC_POLL_MS` |  |
| `brcmfmac_ps_off` | K | `lx_cfg.c` | `CONFIG_BRCMFMAC_PS_OFF` |  |
| `brcmfmac_tcm_idx` | K | `lx_brcmf.c` | `CONFIG_BRCMFMAC_TCM_IDX` |  |
| `sta_rejoin` | K | `hakios.sta.c` | `CONFIG_STA_REJOIN` |  |
| `wifi` | KU | `hakios.wifi.c`, `net_test.m` | `CONFIG_WIFI` |  |
| `wifi_again` | K | `hakios.wifi.c` | `CONFIG_WIFI_AGAIN` |  |
| `wifi_ask` | K | `hakios.wifi.c` | `CONFIG_WIFI_ASK` |  |
| `wifi_ba` | K | `lx_80211.c` | `CONFIG_WIFI_BA` | implied by wifi=1 |
| `wifi_cal` | K | `hakios.wlfw.c` | `CONFIG_WIFI_CAL` |  |
| `wifi_dirty` | K | `hakios.wifi.c` | `CONFIG_WIFI_DIRTY` |  |
| `wifi_dma_at` | K | `hakios.lx.c` | `CONFIG_WIFI_DMA_AT` |  |
| `wifi_ending` | K | `lx_bus.c` | `CONFIG_WIFI_ENDING` |  |
| `wifi_file` | K | `hakios.wifi.c` | `CONFIG_WIFI_FILE` |  |
| `wifi_fine` | K | `hakios.wifi.c` | `CONFIG_WIFI_FINE` |  |
| `wifi_hold` | K | `lx_bus.c` | `CONFIG_WIFI_HOLD` |  |
| `wifi_irq` | K | `lx_bus.c` | `CONFIG_WIFI_IRQ` | implied by wifi=1 |
| `wifi_join` | K | `lx_bus.c` | `CONFIG_WIFI_JOIN` |  |
| `wifi_keep` | K | `hakios.wifi.c` | `CONFIG_WIFI_KEEP` | implied by wifi=1 |
| `wifi_listen` | K | `hakios.wifi.c` | `CONFIG_WIFI_LISTEN` |  |
| `wifi_loud` | K | `hakios.wifi.c` | `CONFIG_WIFI_LOUD` |  |
| `wifi_lx` | K | `hakios.wifi.c`, `lx_bus.c` | `CONFIG_WIFI_LX` | implied by wifi=1 (as 2) |
| `wifi_lx_step` | K | `lx_base.c` | `CONFIG_WIFI_LX_STEP` |  |
| `wifi_mac` | K | `hakios.bcm4361.c`, `hakios.wifi.c` | `CONFIG_WIFI_MAC` |  |
| `wifi_mission` | K | `hakios.wlfw.c` | `CONFIG_WIFI_MISSION` |  |
| `wifi_new` | K | `hakios.wifi.c` | `CONFIG_WIFI_NEW` |  |
| `wifi_noise` | K | `hakios.apple80211.c` | `CONFIG_WIFI_NOISE` |  |
| `wifi_pause` | K | `hakios.wifi.c` | `CONFIG_WIFI_PAUSE` |  |
| `wifi_pcie` | K | `(patch)`, `hakios.exynos_pcie.c`, `starlte_wifi.c` | `CONFIG_WIFI_PCIE` |  |
| `wifi_pcie_coherent` | K | `hakios.exynos_pcie.c` | `CONFIG_WIFI_PCIE_COHERENT` |  |
| `wifi_pcie_mmu_bypass` | K | `hakios.exynos_pcie.c` | `CONFIG_WIFI_PCIE_MMU_BYPASS` |  |
| `wifi_pcie_mmu_probe` | K | `hakios.exynos_pcie.c` | `CONFIG_WIFI_PCIE_MMU_PROBE` |  |
| `wifi_pcie_tries` | K | `hakios.exynos_pcie.c` | `CONFIG_WIFI_PCIE_TRIES` |  |
| `wifi_pcie_ungate` | K | `hakios.exynos_pcie.c` | `CONFIG_WIFI_PCIE_UNGATE` |  |
| `wifi_psk` | K | `hakios.brcmfmac.c` | `CONFIG_WIFI_PSK` |  |
| `wifi_quiet` | K | `lx_bus.c` | `CONFIG_WIFI_QUIET` |  |
| `wifi_radio_read` | K | `hakios.wifi.c` | `CONFIG_WIFI_RADIO_READ` |  |
| `wifi_ready` | K | `hakios.wlfw.c` | `CONFIG_WIFI_READY` |  |
| `wifi_relink` | K | `hakios.apple80211.c` | `CONFIG_WIFI_RELINK` |  |
| `wifi_return` | K | `hakios.wifi.c` | `CONFIG_WIFI_RETURN` |  |
| `wifi_rssi_probe` | K | `hakios.apple80211.c` | `CONFIG_WIFI_RSSI_PROBE` |  |
| `wifi_scan` | K | `lx_bus.c` | `CONFIG_WIFI_SCAN` |  |
| `wifi_smmu` | K | `hakios.wifi.c` | `CONFIG_WIFI_SMMU` | implied by wifi=1 (as 2) |
| `wifi_ssid` | K | `hakios.brcmfmac.c` | `CONFIG_WIFI_SSID` |  |
| `wifi_station` | K | `lx_bus.c` | `CONFIG_WIFI_STATION` | implied by wifi=1 |
| `wifi_step` | K | `hakios.wifi.c` | `CONFIG_WIFI_STEP` |  |
| `wifi_wait` | K | `hakios.wifi.c` | `CONFIG_WIFI_WAIT` |  |
| `wifi_watch` | K | `hakios.wifi.c` | `CONFIG_WIFI_WATCH` |  |
| `wifi_wide` | K | `lx_80211.c` | `CONFIG_WIFI_WIDE` | implied by wifi=1 |

## Cellular (63)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `modem` | K | `hakios.mpss.c` | `CONFIG_MODEM` |  |
| `modem_again` | K | `hakios.mpss.c` | `CONFIG_MODEM_AGAIN` |  |
| `modem_apn` | K | `hakios.mpss.c` | `CONFIG_MODEM_APN` |  |
| `modem_buffer` | K | `hakios.mpss.c` | `CONFIG_MODEM_BUFFER` |  |
| `modem_data_nobind` | K | `hakios.mpss.c` | `CONFIG_MODEM_DATA_NOBIND` |  |
| `modem_data_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_DATA_OFF` |  |
| `modem_data_wait` | K | `hakios.mpss.c` | `CONFIG_MODEM_DATA_WAIT` |  |
| `modem_dpm_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_DPM_OFF` |  |
| `modem_ipa` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA` |  |
| `modem_ipa_bus_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_BUS_OFF` |  |
| `modem_ipa_data_off` | K | `hakios.ipa.c` | `CONFIG_MODEM_IPA_DATA_OFF` |  |
| `modem_ipa_data_trace` | K | `hakios.cell.c`, `hakios.ipa.c` | `CONFIG_MODEM_IPA_DATA_TRACE` |  |
| `modem_ipa_fw` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_FW` |  |
| `modem_ipa_fw_at` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_FW_AT` |  |
| `modem_ipa_gsi_enable` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_GSI_ENABLE` |  |
| `modem_ipa_item` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_ITEM` |  |
| `modem_ipa_no_probe` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_NO_PROBE` |  |
| `modem_ipa_quiet` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_QUIET` |  |
| `modem_ipa_raw` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_RAW` |  |
| `modem_ipa_routes` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_ROUTES` |  |
| `modem_ipa_skip_uc` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_SKIP_UC` |  |
| `modem_ipa_smmu_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_IPA_SMMU_OFF` |  |
| `modem_keep` | K | `hakios.mpss.c` | `CONFIG_MODEM_KEEP` |  |
| `modem_listen` | K | `hakios.mpss.c` | `CONFIG_MODEM_LISTEN` |  |
| `modem_nas_wait` | K | `hakios.mpss.c` | `CONFIG_MODEM_NAS_WAIT` |  |
| `modem_new` | K | `hakios.mpss.c` | `CONFIG_MODEM_NEW` |  |
| `modem_no_ipa_qmi` | K | `hakios.mpss.c` | `CONFIG_MODEM_NO_IPA_QMI` |  |
| `modem_no_nav` | K | `hakios.mpss.c` | `CONFIG_MODEM_NO_NAV` |  |
| `modem_no_tftp` | K | `hakios.mpss.c` | `CONFIG_MODEM_NO_TFTP` |  |
| `modem_online` | K | `hakios.mpss.c` | `CONFIG_MODEM_ONLINE` |  |
| `modem_pause` | K | `hakios.mpss.c` | `CONFIG_MODEM_PAUSE` |  |
| `modem_return` | K | `hakios.mpss.c` | `CONFIG_MODEM_RETURN` |  |
| `modem_rmtfs_delay` | K | `hakios.mpss.c` | `CONFIG_MODEM_RMTFS_DELAY` |  |
| `modem_rmtfs_rw_fake` | K | `hakios.mpss.c` | `CONFIG_MODEM_RMTFS_RW_FAKE` |  |
| `modem_rmtfs_rw_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_RMTFS_RW_OFF` |  |
| `modem_share_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_SHARE_OFF` |  |
| `modem_share_test` | K | `hakios.mpss.c` | `CONFIG_MODEM_SHARE_TEST` |  |
| `modem_sim_probe_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_SIM_PROBE_OFF` |  |
| `modem_sim_switch_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_SIM_SWITCH_OFF` |  |
| `modem_step` | K | `hakios.mpss.c` | `CONFIG_MODEM_STEP` |  |
| `modem_wait` | K | `hakios.mpss.c` | `CONFIG_MODEM_WAIT` |  |
| `modem_wda_off` | K | `hakios.mpss.c` | `CONFIG_MODEM_WDA_OFF` |  |
| `s5400` | K | `hakios.s5400.c` | `CONFIG_S5400` |  |
| `s5400_apn` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_APN` |  |
| `s5400_hwid` | K | `hakios.s5400_files.c` | `CONFIG_S5400_HWID` |  |
| `s5400_kb` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_KB` |  |
| `s5400_power` | K | `hakios.s5400.c` | `CONFIG_S5400_POWER` |  |
| `s5400_radio` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_RADIO` |  |
| `s5400_route` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_ROUTE` |  |
| `s5400_sim` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_SIM` |  |
| `s5400_sleep` | K | `hakios.s5400_link.c` | `CONFIG_S5400_SLEEP` |  |
| `s5400_user` | K | `hakios.s5400_radio.c` | `CONFIG_S5400_USER` |  |
| `soc_cmd_db` | K | `hakios.mpss.c` | `CONFIG_SOC_CMD_DB` |  |
| `soc_gsi_base` | K | `hakios.ipa.c` | `CONFIG_SOC_GSI_BASE` |  |
| `soc_imem` | K | `hakios.mpss.c` | `CONFIG_SOC_IMEM` |  |
| `soc_ipa_base` | K | `hakios.ipa.c` | `CONFIG_SOC_IPA_BASE` |  |
| `soc_ipa_fw` | K | `hakios.mpss.c` | `CONFIG_SOC_IPA_FW` |  |
| `soc_ipa_stream` | K | `hakios.mpss.c` | `CONFIG_SOC_IPA_STREAM` |  |
| `soc_ipa_stream_uc` | K | `hakios.mpss.c` | `CONFIG_SOC_IPA_STREAM_UC` |  |
| `soc_mpss_mem` | K | `hakios.mpss.c` | `CONFIG_SOC_MPSS_MEM` |  |
| `soc_pas_ipa` | K | `hakios.mpss.c` | `CONFIG_SOC_PAS_IPA` |  |
| `soc_pas_mpss` | K | `hakios.mpss.c` | `CONFIG_SOC_PAS_MPSS` |  |
| `soc_smem` | K | `hakios.mpss.c`, `hakios.socinfo.c` | `CONFIG_SOC_SMEM` |  |

## Audio and battery (80)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `abox` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX` |  |
| `abox_bass` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_BASS` |  |
| `abox_bclk_on` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_BCLK_ON` |  |
| `abox_burst` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_BURST` |  |
| `abox_dvfs` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_DVFS` |  |
| `abox_fw` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_FW` |  |
| `abox_gain` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_GAIN` |  |
| `abox_hpf` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_HPF` |  |
| `abox_mic` | K | `hakios.cs47l93.c`, `hakios.exynos_abox.c` | `CONFIG_ABOX_MIC` |  |
| `abox_mmu_off` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_MMU_OFF` |  |
| `abox_rdma_ctrl0` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_RDMA_CTRL0` |  |
| `abox_rdma_ctrl1` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_RDMA_CTRL1` |  |
| `abox_rdma_fmt` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_RDMA_FMT` |  |
| `abox_ring_pa` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_RING_PA` |  |
| `abox_rmem` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_RMEM` |  |
| `abox_route` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_ROUTE` |  |
| `abox_sbank` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_SBANK` |  |
| `abox_secs` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_SECS` |  |
| `abox_syspower` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_SYSPOWER` |  |
| `abox_tone` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_TONE` |  |
| `abox_vol` | K | `hakios.exynos_abox.c` | `CONFIG_ABOX_VOL` |  |
| `adsp` | K | `hakios.adsp.c` | `CONFIG_ADSP` |  |
| `adsp_again` | K | `hakios.adsp.c` | `CONFIG_ADSP_AGAIN` |  |
| `adsp_apr_wait` | K | `hakios.adsp.c` | `CONFIG_ADSP_APR_WAIT` |  |
| `adsp_keep` | K | `hakios.adsp.c` | `CONFIG_ADSP_KEEP` |  |
| `adsp_listen` | K | `hakios.adsp.c` | `CONFIG_ADSP_LISTEN` |  |
| `adsp_new` | K | `hakios.adsp.c` | `CONFIG_ADSP_NEW` |  |
| `adsp_pause` | K | `hakios.adsp.c` | `CONFIG_ADSP_PAUSE` |  |
| `adsp_return` | K | `hakios.adsp.c` | `CONFIG_ADSP_RETURN` |  |
| `adsp_step` | K | `hakios.adsp.c` | `CONFIG_ADSP_STEP` |  |
| `adsp_wait` | K | `hakios.adsp.c` | `CONFIG_ADSP_WAIT` |  |
| `battery` | KL | `hakios.adsp.c`, `hakios.battery.c`, `hakios.scfb_battery.c`, `loader.c` | `CONFIG_BATTERY` |  |
| `battery_shared_pa` | K | `hakios.battery.c` |  | the loader (the address of its charger page) |
| `battery_stop` | K | `hakios.battguard.c` | `CONFIG_BATTERY_STOP` |  |
| `battery_stop_poll` | K | `hakios.battguard.c` | `CONFIG_BATTERY_STOP_POLL` |  |
| `battmgr` | K | `hakios.adsp.c` | `CONFIG_BATTMGR` |  |
| `cs47l93` | K | `hakios.cs47l93.c` | `CONFIG_CS47L93` |  |
| `cs47l93_div` | K | `hakios.cs47l93.c` | `CONFIG_CS47L93_DIV` |  |
| `cs47l93_hp` | K | `hakios.cs47l93.c` | `CONFIG_CS47L93_HP` |  |
| `cs47l93_hp_vol` | K | `hakios.cs47l93.c` | `CONFIG_CS47L93_HP_VOL` |  |
| `cs47l93_mic_vol` | K | `hakios.cs47l93.c` | `CONFIG_CS47L93_MIC_VOL` |  |
| `lga_amp` | K | `hakios.lga_amp.c` | `CONFIG_LGA_AMP` |  |
| `lga_sound` | K | `hakios.lga_sound.c` | `CONFIG_LGA_SOUND` |  |
| `lga_sound_below` | K | `hakios.lga_sound.c` | `CONFIG_LGA_SOUND_BELOW` |  |
| `lga_sound_mic` | K | `hakios.lga_sound.c` | `CONFIG_LGA_SOUND_MIC` |  |
| `lga_sound_tone` | K | `hakios.lga_sound.c` | `CONFIG_LGA_SOUND_TONE` |  |
| `max77705` | K | `hakios.max77705.c` | `CONFIG_MAX77705` |  |
| `max77705_afc` | K | `hakios.max77705_guard.h` | `CONFIG_MAX77705_AFC` |  |
| `max77705_chg` | K | `hakios.max77705_guard.h` | `CONFIG_MAX77705_CHG` |  |
| `max77705_diag` | K | `hakios.max77705.c` | `CONFIG_MAX77705_DIAG` |  |
| `max77705_fg_s` | K | `hakios.max77705.c` | `CONFIG_MAX77705_FG_S` |  |
| `max77705_haptic` | K | `hakios.max77705.c` | `CONFIG_MAX77705_HAPTIC` |  |
| `max77705_ipclk` | K | `hakios.max77705.c` | `CONFIG_MAX77705_IPCLK` |  |
| `max77705_siop` | K | `hakios.max77705_guard.h` | `CONFIG_MAX77705_SIOP` |  |
| `max77705_steps` | K | `hakios.max77705.c` | `CONFIG_MAX77705_STEPS` |  |
| `max77705_usbsw` | K | `hakios.max77705.c` | `CONFIG_MAX77705_USBSW` |  |
| `max77705_wdt` | K | `hakios.max77705.c` | `CONFIG_MAX77705_WDT` |  |
| `max98506` | K | `hakios.max98506.c` | `CONFIG_MAX98506` |  |
| `max98506_boost` | K | `hakios.max98506.c` | `CONFIG_MAX98506_BOOST` |  |
| `max98506_gain` | K | `hakios.max98506.c` | `CONFIG_MAX98506_GAIN` |  |
| `max98512` | K | `hakios.max98512.c` | `CONFIG_MAX98512` |  |
| `max98512_gain` | K | `hakios.max98512.c` | `CONFIG_MAX98512_GAIN` |  |
| `mic` | K | `hakios.mic.c` | `CONFIG_MIC` |  |
| `mic_adc` | K | `hakios.mic.c` | `CONFIG_MIC_ADC` |  |
| `mic_input` | K | `hakios.mic.c` | `CONFIG_MIC_INPUT` |  |
| `mic_main` | K | `hakios.mic.c` | `CONFIG_MIC_MAIN` |  |
| `mic_secs` | K | `hakios.mic.c` | `CONFIG_MIC_SECS` |  |
| `mic_tap` | K | `hakios.mic.c` | `CONFIG_MIC_TAP` |  |
| `mic_test` | K | `hakios.mic.c` | `CONFIG_MIC_TEST` |  |
| `rec_sound` | K | `hakios.audio.c` | `CONFIG_REC_SOUND` |  |
| `rec_sound_fed` | K | `hakios.audio.c` | `CONFIG_REC_SOUND_FED` |  |
| `rec_sound_mic` | K | `hakios.audio.c` | `CONFIG_REC_SOUND_MIC` |  |
| `sound` | K | `hakios.sound.c` | `CONFIG_SOUND` |  |
| `sound_below` | K | `hakios.sound.c` | `CONFIG_SOUND_BELOW` |  |
| `sound_gain` | K | `hakios.sound.c` | `CONFIG_SOUND_GAIN` |  |
| `sound_guard_as` | K | `hakios.sound.c` | `CONFIG_SOUND_GUARD_AS` |  |
| `sound_pause` | K | `hakios.sound.c` | `CONFIG_SOUND_PAUSE` |  |
| `sound_secs` | K | `hakios.sound.c` | `CONFIG_SOUND_SECS` |  |
| `speaker_probe` | K | `hakios.speaker.c` | `CONFIG_SPEAKER_PROBE` |  |
| `virtio_sound` | K | `hakios.virtio_sound.c` | `CONFIG_VIRTIO_SOUND` |  |

## Cameras (44)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `cam` | KL | `hakios.camera.c`, `loader.c` | `CONFIG_CAM` |  |
| `cam_after` | K | `hakios.camera.c` | `CONFIG_CAM_AFTER` |  |
| `cam_fake` | K | `hakios.camera.c` | `CONFIG_CAM_FAKE` |  |
| `cam_fake_fps` | K | `hakios.camera.c` | `CONFIG_CAM_FAKE_FPS` |  |
| `cam_frames` | K | `hakios.camera.c` | `CONFIG_CAM_FRAMES` |  |
| `cam_gain` | K | `hakios.camera.c` | `CONFIG_CAM_GAIN` |  |
| `cam_keep_mb` | K | `hakios.camera.c` | `CONFIG_CAM_KEEP_MB` |  |
| `cam_mode` | K | `hakios.camera.c` | `CONFIG_CAM_MODE` |  |
| `cam_pattern` | K | `hakios.camera.c` | `CONFIG_CAM_PATTERN` |  |
| `cam_s9` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c`, `hakios.exynos_iris.c`, `hakios.s2mpb02_torch.c` | `CONFIG_CAM_S9` |  |
| `cam_s9_addr` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_ADDR` |  |
| `cam_s9_ae` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_AE` |  |
| `cam_s9_ae_frames` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_AE_FRAMES` |  |
| `cam_s9_always` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_ALWAYS` |  |
| `cam_s9_bayer` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_BAYER` |  |
| `cam_s9_cached` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_CACHED` |  |
| `cam_s9_dgain` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_DGAIN` |  |
| `cam_s9_exp` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_EXP` |  |
| `cam_s9_front_xform` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_FRONT_XFORM` |  |
| `cam_s9_gain` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_GAIN` |  |
| `cam_s9_ipclk` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_IPCLK` |  |
| `cam_s9_ispdiv` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_ISPDIV` |  |
| `cam_s9_mmu_probe` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_MMU_PROBE` |  |
| `cam_s9_pack12` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_PACK12` |  |
| `cam_s9_probe` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_PROBE` |  |
| `cam_s9_rear_turn` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_TURN` |  |
| `cam_s9_rear_xform` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_REAR_XFORM` |  |
| `cam_s9_sat` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_SAT` |  |
| `cam_s9_selfread` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_SELFREAD` |  |
| `cam_s9_selfread_focus` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_SELFREAD_FOCUS` |  |
| `cam_s9_selfread_switch` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_SELFREAD_SWITCH` |  |
| `cam_s9_selfread_x` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_SELFREAD_X` |  |
| `cam_s9_selfread_y` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_S9_SELFREAD_Y` |  |
| `cam_s9_stride` | K | `hakios.exynos_camera.c`, `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_STRIDE` |  |
| `cam_sensor` | K | `hakios.camera.c` | `CONFIG_CAM_SENSOR` |  |
| `cam_settle` | K | `hakios.camera.c` | `CONFIG_CAM_SETTLE` |  |
| `cam_shutter` | K | `hakios.camera.c` | `CONFIG_CAM_SHUTTER` |  |
| `cam_switch` | K | `hakios.exynos_camera.c` | `CONFIG_CAM_SWITCH` |  |
| `cam_vblank` | K | `hakios.camera.c` | `CONFIG_CAM_VBLANK` |  |
| `sccam.addr` | K | `hakios.camera.c`, `hakios.sccam_torch.c` | `CONFIG_SCCAM_ADDR` |  |
| `sccam.h` | K | `hakios.camera.c` | `CONFIG_SCCAM_H` |  |
| `sccam.size` | K | `hakios.camera.c` | `CONFIG_SCCAM_SIZE` |  |
| `sccam.turn` | K | `hakios.camera.c` | `CONFIG_SCCAM_TURN` |  |
| `sccam.w` | K | `hakios.camera.c` | `CONFIG_SCCAM_W` |  |

## Sensors (21)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `lga_gnss` | K | `hakios.lga_gnss.c` | `CONFIG_LGA_GNSS` |  |
| `shub` | K | `hakios.ssp.c` | `CONFIG_SHUB` |  |
| `shub_acc_cal` | K | `hakios.ssp.c` | `CONFIG_SHUB_ACC_CAL` |  |
| `shub_acc_pos` | K | `hakios.ssp.c` | `CONFIG_SHUB_ACC_POS` |  |
| `shub_ap_awake` | K | `hakios.ssp.c` | `CONFIG_SHUB_AP_AWAKE` |  |
| `shub_chub_on` | K | `hakios.ssp.c` | `CONFIG_SHUB_CHUB_ON` |  |
| `shub_cold` | K | `hakios.ssp.c` | `CONFIG_SHUB_COLD` |  |
| `shub_gnss_probe` | K | `hakios.ssp.c` | `CONFIG_SHUB_GNSS_PROBE` |  |
| `shub_gyro_cal` | K | `hakios.ssp.c` | `CONFIG_SHUB_GYRO_CAL` |  |
| `shub_lcd` | K | `hakios.ssp.c` | `CONFIG_SHUB_LCD` |  |
| `shub_log` | K | `hakios.ssp.c` | `CONFIG_SHUB_LOG` |  |
| `shub_logtext` | K | `hakios.ssp.c` | `CONFIG_SHUB_LOGTEXT` |  |
| `shub_mag` | K | `hakios.ssp.c` | `CONFIG_SHUB_MAG` |  |
| `shub_ms` | K | `hakios.ssp.c` | `CONFIG_SHUB_MS` |  |
| `shub_off_keep` | K | `hakios.ssp.c` | `CONFIG_SHUB_OFF_KEEP` |  |
| `shub_off_ms` | K | `hakios.ssp.c` | `CONFIG_SHUB_OFF_MS` |  |
| `shub_peek` | K | `hakios.ssp.c` | `CONFIG_SHUB_PEEK` |  |
| `shub_say` | K | `hakios.ssp.c` | `CONFIG_SHUB_SAY` |  |
| `shub_selfread` | K | `hakios.ssp.c` | `CONFIG_SHUB_SELFREAD` |  |
| `shub_sensors` | K | `hakios.ssp.c` | `CONFIG_SHUB_SENSORS` |  |
| `shub_stop` | K | `hakios.ssp.c` | `CONFIG_SHUB_STOP` |  |

## Touch and buttons (21)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `buttons` | K | `hakios.buttons.c` | `CONFIG_BUTTONS` |  |
| `buttons_steps` | K | `hakios.buttons.c` | `CONFIG_BUTTONS_STEPS` |  |
| `exynos_keys` | K | `hakios.exynos_keys.c` | `CONFIG_EXYNOS_KEYS` |  |
| `lga_keys` | K | `hakios.lga_keys.c` | `CONFIG_LGA_KEYS` |  |
| `press_power` | K | `hakios.buttons.c` | `CONFIG_PRESS_POWER` |  |
| `press_power_ms` | K | `hakios.buttons.c` | `CONFIG_PRESS_POWER_MS` |  |
| `s6sy761` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761` |  |
| `s6sy761_ipclk` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_IPCLK` |  |
| `s6sy761_ldo` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_LDO` |  |
| `s6sy761_pri` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_PRI` |  |
| `s6sy761_steps` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_STEPS` |  |
| `s6sy761_stop` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_STOP` |  |
| `s6sy761_trace` | K | `hakios.s6sy761.c` | `CONFIG_S6SY761_TRACE` |  |
| `touch_coalesce` | K | `hakios.input.c` | `CONFIG_TOUCH_COALESCE` |  |
| `touch_dark_poll` | K | `hakios.lga_touch.c`, `hakios.s6sy761.c` | `CONFIG_TOUCH_DARK_POLL` |  |
| `touch_flip` | K | `hakios.goodix.c` | `CONFIG_TOUCH_FLIP` |  |
| `touch_poll_us` | K | `hakios.goodix.c` | `CONFIG_TOUCH_POLL_US` |  |
| `touch_rate` | K | `hakios.goodix.c` | `CONFIG_TOUCH_RATE` |  |
| `touch_spi_hz` | K | `hakios.goodix.c` | `CONFIG_TOUCH_SPI_HZ` |  |
| `touchscreen` | K | `hakios.buttons.c`, `hakios.goodix.c` | `CONFIG_TOUCHSCREEN` |  |
| `virtio_input` | K | `hakios.virtio_input.c` | `CONFIG_VIRTIO_INPUT` |  |

## Storage and APFS (64)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `abl_fdt` | K | `hakios.lga_abl.c`, `hakios.lga_vpu_service.c`, `hakios.ufshc.lga.h` | `CONFIG_ABL_FDT` |  |
| `apfs_cheap` | K | `apfs_vfsops.c` | `CONFIG_APFS_CHEAP` |  |
| `apfs_check` | K | `hakios.apfs_check.c` | `CONFIG_APFS_CHECK` |  |
| `apfs_chunk` | K | `hakios.apfs_check.c` | `CONFIG_APFS_CHUNK` |  |
| `apfs_contents` | K | `hakios.apfs_check.c` | `CONFIG_APFS_CONTENTS` |  |
| `apfs_depth` | K | `hakios.apfs_check.c` | `CONFIG_APFS_DEPTH` |  |
| `apfs_dev` | K | `hakios.apfs_check.c` | `CONFIG_APFS_DEV` |  |
| `apfs_hash` | K | `hakios.apfs_check.c` | `CONFIG_APFS_HASH` |  |
| `apfs_max` | K | `hakios.apfs_check.c` | `CONFIG_APFS_MAX` |  |
| `apfs_meta_cluster` | K | `apfs_vfsops.c` | `CONFIG_APFS_META_CLUSTER` |  |
| `apfs_mnt` | K | `hakios.apfs_check.c` | `CONFIG_APFS_MNT` |  |
| `apfs_par` | K | `apfs_vfsops.c` | `CONFIG_APFS_PAR` |  |
| `apfs_root_c` | K | `apfs_vfsops.c` | `CONFIG_APFS_ROOT_C` |  |
| `apfs_root_v` | K | `apfs_vfsops.c` | `CONFIG_APFS_ROOT_V` |  |
| `apfs_round` | K | `apfs_vfsops.c` | `CONFIG_APFS_ROUND` |  |
| `apfs_skip` | K | `hakios.apfs_check.c` | `CONFIG_APFS_SKIP` |  |
| `apfs_sparse` | K | `hakios.sparse.c` | `CONFIG_APFS_SPARSE` |  |
| `apfs_store_len` | K | `hakios.apfs_check.c` | `CONFIG_APFS_STORE_LEN` |  |
| `apfs_store_note` | K | `hakios.apfs_check.c` | `CONFIG_APFS_STORE_NOTE` |  |
| `apfs_store_seed` | K | `hakios.apfs_check.c` | `CONFIG_APFS_STORE_SEED` |  |
| `apfs_subtree` | K | `hakios.apfs_check.c` | `CONFIG_APFS_SUBTREE` |  |
| `apfs_threads` | K | `hakios.apfs_check.c` | `CONFIG_APFS_THREADS` |  |
| `apfs_ubc_read` | K | `apfs_vfsops.c` | `CONFIG_APFS_UBC_READ` |  |
| `apfs_volume` | K | `hakios.apfs_check.c` | `CONFIG_APFS_VOLUME` |  |
| `apfs_volume_at` | K | `hakios.apfs_check.c` | `CONFIG_APFS_VOLUME_AT` |  |
| `apfs_walkers` | K | `hakios.apfs_check.c` | `CONFIG_APFS_WALKERS` |  |
| `apfs_write_at` | K | `hakios.apfs_check.c` | `CONFIG_APFS_WRITE_AT` |  |
| `apfs_write_byte` | K | `hakios.apfs_check.c` | `CONFIG_APFS_WRITE_BYTE` |  |
| `apfs_write_len` | K | `hakios.apfs_check.c` | `CONFIG_APFS_WRITE_LEN` |  |
| `apfs_write_path` | K | `hakios.apfs_check.c` | `CONFIG_APFS_WRITE_PATH` |  |
| `filevol_qemu_test` | KU | `hakios.filevol.c`, `init.c` | `CONFIG_FILEVOL_QEMU_TEST` |  |
| `rootrw` | K | `(patch)`, `hakios.ufs_dev.c` | `CONFIG_ROOTRW` |  |
| `sdcard` | K | `hakios.exynos_sd.c` | `CONFIG_SDCARD` |  |
| `system_apfs` | KU | `hakios.filevol.c`, `hakios.ufs.c`, `init.c` | `CONFIG_SYSTEM_APFS` |  |
| `ufs` | KL | `hakios.ufs.c`, `loader.c` | `CONFIG_UFS` |  |
| `ufs_bench` | K | `hakios.ufs.c` | `CONFIG_UFS_BENCH` |  |
| `ufs_check` | K | `hakios.ufs.c` | `CONFIG_UFS_CHECK` |  |
| `ufs_native` | KL | `hakios.ufs.c`, `hakios.ufshc_own.c`, `loader.c` | `CONFIG_UFS_NATIVE` |  |
| `ufs_native_allow` | K | `hakios.ufs_rw.c` | `CONFIG_UFS_NATIVE_ALLOW` |  |
| `ufs_native_bench` | K | `hakios.ufs.c`, `hakios.ufs_own.c` | `CONFIG_UFS_NATIVE_BENCH` |  |
| `ufs_native_buffer` | K | `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_BUFFER` |  |
| `ufs_native_cached` | K | `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_CACHED` |  |
| `ufs_native_check` | K | `hakios.ufs.c` | `CONFIG_UFS_NATIVE_CHECK` |  |
| `ufs_native_cold` | K | `hakios.ufshc.c` | `CONFIG_UFS_NATIVE_COLD` |  |
| `ufs_native_encrypt` | K | `hakios.ufs_rw.c` | `CONFIG_UFS_NATIVE_ENCRYPT` |  |
| `ufs_native_h8exit` | K | `hakios.ufshc.c` | `CONFIG_UFS_NATIVE_H8EXIT` |  |
| `ufs_native_hang` | K | `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_HANG` |  |
| `ufs_native_leave` | K | `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_LEAVE` |  |
| `ufs_native_log` | K | `hakios.ufs.c` | `CONFIG_UFS_NATIVE_LOG` |  |
| `ufs_native_ro` | KU | `hakios.filevol.c`, `hakios.ufs.c`, `hakios.ufs_takeover.c`, `hakios.ufshc.lga.h`, `hakios.ufshc_shared.c`, `init.c` | `CONFIG_UFS_NATIVE_RO` |  |
| `ufs_native_slots` | K | `hakios.ufshc.c`, `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_SLOTS` |  |
| `ufs_native_soak` | K | `hakios.ufs_takeover.c` | `CONFIG_UFS_NATIVE_SOAK` |  |
| `ufs_native_soc` | K | `hakios.filevol.c`, `hakios.ufs_part.c`, `hakios.ufs_takeover.c`, `hakios.ufshc_own.c` | `CONFIG_UFS_NATIVE_SOC` |  |
| `ufs_native_spin` | K | `hakios.ufshc_shared.c` | `CONFIG_UFS_NATIVE_SPIN` |  |
| `ufs_native_step` | K | `hakios.ufshc.c` | `CONFIG_UFS_NATIVE_STEP` |  |
| `ufs_native_test` | K | `hakios.ufs_own.c` | `CONFIG_UFS_NATIVE_TEST` |  |
| `ufs_native_verify` | K | `hakios.ufs_takeover.c` | `CONFIG_UFS_NATIVE_VERIFY` |  |
| `ufs_native_write` | K | `hakios.ufs_own.c` | `CONFIG_UFS_NATIVE_WRITE` |  |
| `ufs_root` | K | `(patch)`, `frankel_stubs.c`, `hakios.ufs_dev.c` | `CONFIG_UFS_ROOT` |  |
| `ufs_shared_pa` | K | `hakios.ufs.c` |  | the loader (the address of its block-service page) |
| `ufs_write` | KL | `hakios.ufs.c`, `loader.c` | `CONFIG_UFS_WRITE` |  |
| `var_save_ms` | K | `hakios.ufs.c` | `CONFIG_VAR_SAVE_MS` |  |
| `virtio_blk` | K | `hakios.virtio_blk.c` | `CONFIG_VIRTIO_BLK` |  |
| `virtio_blk_rw` | K | `hakios.virtio_blk.c` | `CONFIG_VIRTIO_BLK_RW` |  |

## Network (6)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `net_names` | K | `hakios.net.c` | `CONFIG_NET_NAMES` |  |
| `net_trace` | K | `hakios.net.c` | `CONFIG_NET_TRACE` |  |
| `virtio_net` | K | `hakios.virtio_net.c` | `CONFIG_VIRTIO_NET` |  |
| `virtio_net_ssid` | K | `hakios.virtio_net.c` | `CONFIG_VIRTIO_NET_SSID` |  |
| `virtio_net_vsock` | K | `hakios.virtio_net.c` | `CONFIG_VIRTIO_NET_VSOCK` |  |
| `virtio_net_wifi` | K | `hakios.virtio_net.c` | `CONFIG_VIRTIO_NET_WIFI` |  |

## USB (17)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `devsh` | K | `hakios.usb_devsh.c` | `CONFIG_DEVSH` |  |
| `lga_usb` | K | `hakios.lga_usb.c` | `CONFIG_LGA_USB` |  |
| `lga_usbc` | K | `hakios.lga_usbc.c` | `CONFIG_LGA_USBC` |  |
| `usb_disk` | K | `hakios.usb_disk.c` | `CONFIG_USB_DISK` |  |
| `usb_disk_wait` | K | `hakios.usb_disk.c` | `CONFIG_USB_DISK_WAIT` |  |
| `usb_gadget` | K | `hakios.dwc3.c`, `starlte_muic.c` | `CONFIG_USB_GADGET` |  |
| `usb_gadget_clk` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_CLK` |  |
| `usb_gadget_crlf` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_CRLF` |  |
| `usb_gadget_drain` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_DRAIN` |  |
| `usb_gadget_fs` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_FS` |  |
| `usb_gadget_ldo` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_LDO` |  |
| `usb_gadget_poll` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_POLL` |  |
| `usb_gadget_soc` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_SOC` |  |
| `usb_gadget_susphy` | K | `hakios.dwc3.c` | `CONFIG_USB_GADGET_SUSPHY` |  |
| `usb_msc` | K | `hakios.usb_msc.c` | `CONFIG_USB_MSC` |  |
| `usb_msc_mb` | K | `hakios.usb_msc.c` | `CONFIG_USB_MSC_MB` |  |
| `usb_msc_media` | K | `hakios.usb_msc.c` | `CONFIG_USB_MSC_MEDIA` |  |

## Haptics and torch (12)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `haptic` | K | `hakios.haptic.c` | `CONFIG_HAPTIC` |  |
| `haptic_effect` | K | `hakios.haptic.c` | `CONFIG_HAPTIC_EFFECT` |  |
| `haptics` | K | `SweetHaptics.cpp`, `hakios.lga_haptic.c`, `starlte_haptic.c` | `CONFIG_HAPTICS` |  |
| `lga_haptic` | K | `hakios.lga_haptic.c` | `CONFIG_LGA_HAPTIC` |  |
| `lga_haptic_max` | K | `hakios.lga_haptic.c` | `CONFIG_LGA_HAPTIC_MAX` |  |
| `lga_haptic_ms` | K | `hakios.lga_haptic.c` | `CONFIG_LGA_HAPTIC_MS` |  |
| `lga_haptic_wave` | K | `hakios.lga_haptic.c` | `CONFIG_LGA_HAPTIC_WAVE` |  |
| `torch` | KL | `hakios.exynos_iris.c`, `hakios.s2mpb02_torch.c`, `hakios.sccam_torch.c`, `hakios.torch.c`, `loader.c`, `starlte_torch.c` | `CONFIG_TORCH` |  |
| `torch_code_max` | K | `hakios.s2mpb02_torch.c` | `CONFIG_TORCH_CODE_MAX` |  |
| `torch_flash_ms` | K | `hakios.s2mpb02_torch.c` | `CONFIG_TORCH_FLASH_MS` |  |
| `torch_max_s` | K | `hakios.s2mpb02_torch.c`, `hakios.torch.c`, `starlte_torch.c` | `CONFIG_TORCH_MAX_S` |  |
| `torch_secs` | K | `hakios.s2mpb02_torch.c`, `hakios.torch.c` | `CONFIG_TORCH_SECS` |  |

## Chip, thermal and PMIC (32)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `halt_off` | K | `(patch)`, `hakios.exynos_poweroff.c` | `CONFIG_HALT_OFF` |  |
| `lga_aoc` | K | `hakios.lga_aoc.c`, `hakios.lga_gsa.c` | `CONFIG_LGA_AOC` |  |
| `lga_aoc_power` | K | `hakios.lga_aoc.c` | `CONFIG_LGA_AOC_POWER` |  |
| `lga_aoc_restart` | K | `hakios.lga_aoc.c` | `CONFIG_LGA_AOC_RESTART` |  |
| `lga_cpm` | K | `hakios.lga_cpm.c`, `hakios.lga_cpufreq.c`, `hakios.lga_thermal.c` | `CONFIG_LGA_CPM` |  |
| `lga_cpufreq` | K | `hakios.lga_cpufreq.c` | `CONFIG_LGA_CPUFREQ` |  |
| `lga_cpufreq_log` | K | `hakios.lga_cpufreq.c` | `CONFIG_LGA_CPUFREQ_LOG` |  |
| `lga_cpufreq_max` | K | `hakios.lga_cpufreq.c` | `CONFIG_LGA_CPUFREQ_MAX` |  |
| `lga_thermal` | K | `hakios.lga_cpm.c`, `hakios.lga_thermal.c` | `CONFIG_LGA_THERMAL` |  |
| `lga_thermal_cut` | K | `hakios.lga_thermal.c` | `CONFIG_LGA_THERMAL_CUT` |  |
| `lga_thermal_park` | K | `hakios.lga_thermal.c` | `CONFIG_LGA_THERMAL_PARK` |  |
| `lga_thermal_stop` | K | `hakios.lga_thermal.c` | `CONFIG_LGA_THERMAL_STOP` |  |
| `lga_thermal_watch` | K | `hakios.lga_thermal.c` | `CONFIG_LGA_THERMAL_WATCH` |  |
| `pmic` | K | `hakios.pmic.c` | `CONFIG_PMIC` |  |
| `pmic_list` | K | `hakios.pmic.c` | `CONFIG_PMIC_LIST` |  |
| `shutdown_watch` | K | `hakios.exynos_poweroff.c` | `CONFIG_SHUTDOWN_WATCH` |  |
| `soc_smem_size` | K | `hakios.socinfo.c` | `CONFIG_SOC_SMEM_SIZE` |  |
| `socinfo` | K | `hakios.socinfo.c` | `CONFIG_SOCINFO` |  |
| `thermal` | K | `hakios.thermal.c` | `CONFIG_THERMAL` |  |
| `thermal_log` | K | `hakios.thermal.c` | `CONFIG_THERMAL_LOG` |  |
| `thermal_poll` | K | `hakios.thermal.c` | `CONFIG_THERMAL_POLL` |  |
| `thermal_stop` | K | `hakios.thermal.c` | `CONFIG_THERMAL_STOP` |  |
| `thermal_tm0` | K | `hakios.thermal.c` | `CONFIG_THERMAL_TM0` |  |
| `thermal_tm1` | K | `hakios.thermal.c` | `CONFIG_THERMAL_TM1` |  |
| `tmu` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU` |  |
| `tmu_batt_stop` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_BATT_STOP` |  |
| `tmu_enable` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_ENABLE` |  |
| `tmu_log` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_LOG` |  |
| `tmu_off` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_OFF` |  |
| `tmu_poll` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_POLL` |  |
| `tmu_stop` | K | `(patch)`, `hakios.exynos_tmu.c` | `CONFIG_TMU_STOP` |  |
| `tmu_ungate` | K | `hakios.exynos_tmu.c` | `CONFIG_TMU_UNGATE` |  |

## CPU, memory and boot (184)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `-v` | K | `(patch)` | `CONFIG__V` |  |
| `a5fb_keep_on` | K | `(patch)`, `SweetFramebuffer.cpp` | `CONFIG_A5FB_KEEP_ON` |  |
| `airdrop-compat` | K | `(patch)` | `CONFIG_AIRDROP_COMPAT` |  |
| `amp_e_from` | K | `(patch)`, `starlte_amp.c` | `CONFIG_AMP_E_FROM` |  |
| `amp_spill` | K | `(patch)`, `starlte_amp.c` | `CONFIG_AMP_SPILL` |  |
| `amp_ui_e_from` | K | `(patch)`, `starlte_amp.c` | `CONFIG_AMP_UI_E_FROM` |  |
| `apfs_shared_space` | K | `(patch)` | `CONFIG_APFS_SHARED_SPACE` |  |
| `appstore-compat` | K | `(patch)` | `CONFIG_APPSTORE_COMPAT` |  |
| `appsync` | K | `(patch)` | `CONFIG_APPSYNC` |  |
| `avf_exit` | K | `loader_return.c` | `CONFIG_AVF_EXIT` |  |
| `bindfs_stable_id` | K | `(patch)` | `CONFIG_BINDFS_STABLE_ID` |  |
| `bootcpu` | KL | `loader.c`, `loader_return.c` | `CONFIG_BOOTCPU` |  |
| `cpufreq` | K | `hakios.cpufreq.c` | `CONFIG_CPUFREQ` |  |
| `cpufreq_gov` | K | `(patch)`, `hakios.exynos_cpufreq.c`, `starlte_touch.c` | `CONFIG_CPUFREQ_GOV` |  |
| `cpuload` | K | `hakios.cpufreq.c` | `CONFIG_CPULOAD` |  |
| `ddr` | K | `hakios.cpufreq.c` | `CONFIG_DDR` |  |
| `ddr_rest` | K | `hakios.cpufreq.c` | `CONFIG_DDR_REST` |  |
| `ddr_vote` | K | `hakios.cpufreq.c` | `CONFIG_DDR_VOTE` |  |
| `debug` | K | `(patch)` | `CONFIG_DEBUG` |  |
| `decmpfs_path` | K | `(patch)` | `CONFIG_DECMPFS_PATH` |  |
| `dt2w` | K | `(patch)` | `CONFIG_DT2W` |  |
| `early_log` | K | `loader_return.c` | `CONFIG_EARLY_LOG` |  |
| `emmcprobe` | K | `(patch)` | `CONFIG_EMMCPROBE` |  |
| `epoch` | K | `GenericARMPE.cpp` |  | xl (the host's clock) |
| `esslog` | K | `loader_return.c` | `CONFIG_ESSLOG` |  |
| `extra_ram` | KL | `(patch)`, `hakios_extra_ram.h`, `loader.c` | `CONFIG_EXTRA_RAM` |  |
| `extra_ram_canary` | K | `(patch)` | `CONFIG_EXTRA_RAM_CANARY` |  |
| `extra_ram_mask` | K | `(patch)` | `CONFIG_EXTRA_RAM_MASK` |  |
| `fb_planes` | K | `(patch)` | `CONFIG_FB_PLANES` |  |
| `gic_spi_test` | K | `(patch)` | `CONFIG_GIC_SPI_TEST` |  |
| `gov_frame_lit` | K | `(patch)` | `CONFIG_GOV_FRAME_LIT` |  |
| `gov_frame_lit_ms` | K | `(patch)` | `CONFIG_GOV_FRAME_LIT_MS` |  |
| `gov_idle_after_ms` | K | `(patch)` | `CONFIG_GOV_IDLE_AFTER_MS` |  |
| `gov_idle_big_min` | K | `(patch)` | `CONFIG_GOV_IDLE_BIG_MIN` |  |
| `gov_off_after_s` | K | `(patch)` | `CONFIG_GOV_OFF_AFTER_S` |  |
| `gov_off_big_min` | K | `(patch)` | `CONFIG_GOV_OFF_BIG_MIN` |  |
| `gov_off_log` | K | `(patch)` | `CONFIG_GOV_OFF_LOG` |  |
| `gov_off_ms` | K | `(patch)` | `CONFIG_GOV_OFF_MS` |  |
| `gov_off_park` | K | `(patch)` | `CONFIG_GOV_OFF_PARK` |  |
| `herolog_off_s` | K | `(patch)` | `CONFIG_HEROLOG_OFF_S` |  |
| `hv_wdt_pet` | K | `loader_return.c` |  | the loader, when it has armed the watchdog (the runner also passes it) |
| `ids-compat` | K | `(patch)` | `CONFIG_IDS_COMPAT` |  |
| `ios-auth-compat` | K | `(patch)` | `CONFIG_IOS_AUTH_COMPAT` |  |
| `ktrace-bg` | K | `(patch)` | `CONFIG_KTRACE_BG` |  |
| `lga_suspend` | K | `hakios.lga_suspend.c` | `CONFIG_LGA_SUSPEND` |  |
| `loader_platform` | KLU | `(patch)`, `inject_sb.c`, `loader.c` | `CONFIG_LOADER_PLATFORM` |  |
| `loader_return_after` | KL | `loader.c`, `loader_return.c` |  | xl (XL_SECS) |
| `lowmem` | K | `(patch)` | `CONFIG_LOWMEM` |  |
| `m3off` | K | `(patch)`, `sweet_m3off.c` | `CONFIG_M3OFF` |  |
| `m3off_auto` | K | `(patch)` | `CONFIG_M3OFF_AUTO` |  |
| `machine_name` | K | `GenericARMPE.cpp` | `CONFIG_MACHINE_NAME` |  |
| `max77779` | K | `(patch)`, `hakios.max77779.c` | `CONFIG_MAX77779` |  |
| `membench` | K | `hakios.cpufreq.c` | `CONFIG_MEMBENCH` |  |
| `mfc` | KLU | `(patch)`, `hakios.exynos_mfc.c`, `inject_media.c`, `loader.c`, `starlte_mfc.c` | `CONFIG_MFC` |  |
| `music-bridge` | K | `(patch)` | `CONFIG_MUSIC_BRIDGE` |  |
| `ocp_guard` | K | `(patch)`, `hakios.exynos_cpufreq.c` | `CONFIG_OCP_GUARD` |  |
| `ocp_guard_flags` | K | `(patch)`, `hakios.exynos_cpufreq.c` | `CONFIG_OCP_GUARD_FLAGS` |  |
| `pan` | K | `(patch)` | `CONFIG_PAN` |  |
| `panel_color` | K | `(patch)` | `CONFIG_PANEL_COLOR` |  |
| `perfmap` | K | `(patch)` | `CONFIG_PERFMAP` |  |
| `persona_lax` | K | `(patch)` | `CONFIG_PERSONA_LAX` |  |
| `processor_exit` | K | `(patch)` | `CONFIG_PROCESSOR_EXIT` |  |
| `ramlog` | K | `(patch)` | `CONFIG_RAMLOG` |  |
| `rd` | KL | `(patch)`, `1100-virtio-pci-transport.patch`, `loader.c` | `CONFIG_RD` |  |
| `regtrace` | K | `(patch)` | `CONFIG_REGTRACE` |  |
| `return_cpu` | K | `loader_return.c` | `CONFIG_RETURN_CPU` |  |
| `return_panic` | K | `loader_return.c` | `CONFIG_RETURN_PANIC` |  |
| `rtc_pmic_set` | K | `(patch)` | `CONFIG_RTC_PMIC_SET` |  |
| `sbgl` | KU | `(patch)`, `sbca.c` | `CONFIG_SBGL` |  |
| `sbm_cap_mb` | K | `(patch)` | `CONFIG_SBM_CAP_MB` |  |
| `sbm_client_cap_mb` | K | `(patch)` | `CONFIG_SBM_CLIENT_CAP_MB` |  |
| `sbm_holdings` | K | `(patch)` | `CONFIG_SBM_HOLDINGS` |  |
| `sbm_own` | K | `(patch)` | `CONFIG_SBM_OWN` |  |
| `sbm_pool_mb` | K | `(patch)` | `CONFIG_SBM_POOL_MB` |  |
| `sbm_prof` | K | `(patch)` | `CONFIG_SBM_PROF` |  |
| `sbm_va_quar_ms` | K | `(patch)` | `CONFIG_SBM_VA_QUAR_MS` |  |
| `sbpv` | K | `(patch)` | `CONFIG_SBPV` |  |
| `scionup` | K | `(patch)`, `starlte_reboot.c` | `CONFIG_SCIONUP` |  |
| `sdprobe` | K | `(patch)`, `starlte_sd.c` | `CONFIG_SDPROBE` |  |
| `sgu_depth` | K | `(patch)` | `CONFIG_SGU_DEPTH` |  |
| `sgu_dsball` | K | `(patch)` | `CONFIG_SGU_DSBALL` |  |
| `sgu_dump` | K | `(patch)` | `CONFIG_SGU_DUMP` |  |
| `sgu_flushmem` | K | `(patch)` | `CONFIG_SGU_FLUSHMEM` |  |
| `sgu_flushred` | K | `(patch)` | `CONFIG_SGU_FLUSHRED` |  |
| `sgu_irq` | K | `(patch)` | `CONFIG_SGU_IRQ` |  |
| `sgu_irq_us` | K | `(patch)` | `CONFIG_SGU_IRQ_US` |  |
| `sgu_nap_us` | K | `(patch)` | `CONFIG_SGU_NAP_US` |  |
| `sgu_pc` | K | `(patch)` | `CONFIG_SGU_PC` |  |
| `sgu_pipe` | K | `(patch)` | `CONFIG_SGU_PIPE` |  |
| `sgu_pipe_main` | K | `(patch)` | `CONFIG_SGU_PIPE_MAIN` |  |
| `sgu_pipe_side` | K | `(patch)` | `CONFIG_SGU_PIPE_SIDE` |  |
| `sgu_pri` | K | `(patch)` | `CONFIG_SGU_PRI` |  |
| `sgu_prof` | K | `(patch)` | `CONFIG_SGU_PROF` |  |
| `sgu_slots` | K | `(patch)` | `CONFIG_SGU_SLOTS` |  |
| `sgu_spin_us` | K | `(patch)` | `CONFIG_SGU_SPIN_US` |  |
| `sgu_va_soon_ms` | K | `(patch)` | `CONFIG_SGU_VA_SOON_MS` |  |
| `sgu_wc_attr` | K | `(patch)` | `CONFIG_SGU_WC_ATTR` |  |
| `sgu_wc_sh` | K | `(patch)` | `CONFIG_SGU_WC_SH` |  |
| `sleep_cores` | K | `(patch)`, `GenericARMPE.cpp` | `CONFIG_SLEEP_CORES` |  |
| `sleep_cores_aff1` | K | `(patch)` | `CONFIG_SLEEP_CORES_AFF1` |  |
| `sleep_cores_after` | K | `GenericARMPE.cpp` | `CONFIG_SLEEP_CORES_AFTER` |  |
| `sleep_cores_keep` | K | `(patch)` | `CONFIG_SLEEP_CORES_KEEP` |  |
| `small_cores` | K | `(patch)` | `CONFIG_SMALL_CORES` |  |
| `small_cores_after` | K | `GenericARMPE.cpp` | `CONFIG_SMALL_CORES_AFTER` |  |
| `smpburst` | K | `(patch)` | `CONFIG_SMPBURST` |  |
| `smpburst_at` | K | `(patch)` | `CONFIG_SMPBURST_AT` |  |
| `smpburst_ms` | K | `(patch)` | `CONFIG_SMPBURST_MS` |  |
| `smpburst_s` | K | `(patch)` | `CONFIG_SMPBURST_S` |  |
| `stargpu_cool` | K | `(patch)` | `CONFIG_STARGPU_COOL` |  |
| `stargpu_mv` | K | `(patch)` | `CONFIG_STARGPU_MV` |  |
| `stargpu_selftest` | K | `(patch)` | `CONFIG_STARGPU_SELFTEST` |  |
| `startouch_off_ms` | K | `(patch)` | `CONFIG_STARTOUCH_OFF_MS` |  |
| `sweet_extkit_unsigned_cache` | K | `(patch)` | `CONFIG_SWEET_EXTKIT_UNSIGNED_CACHE` |  |
| `sweet_priv_ent` | K | `(patch)` | `CONFIG_SWEET_PRIV_ENT` |  |
| `sweet_sbx_ext` | K | `(patch)` | `CONFIG_SWEET_SBX_EXT` |  |
| `sweet_sr_spec` | K | `(patch)` | `CONFIG_SWEET_SR_SPEC` |  |
| `sweet_vmlog` | K | `(patch)` | `CONFIG_SWEET_VMLOG` |  |
| `sweetacl` | K | `(patch)` | `CONFIG_SWEETACL` |  |
| `sweetappsandbox` | K | `(patch)` | `CONFIG_SWEETAPPSANDBOX` |  |
| `sweetatpath` | K | `(patch)` | `CONFIG_SWEETATPATH` |  |
| `sweetchg` | K | `(patch)`, `starlte_charger.c` | `CONFIG_SWEETCHG` |  |
| `sweetchg_tstop` | K | `(patch)` | `CONFIG_SWEETCHG_TSTOP` |  |
| `sweetcontee` | K | `(patch)` | `CONFIG_SWEETCONTEE` |  |
| `sweetcrashimg` | K | `(patch)` | `CONFIG_SWEETCRASHIMG` |  |
| `sweetcrashterse` | K | `(patch)` | `CONFIG_SWEETCRASHTERSE` |  |
| `sweeteacces` | K | `(patch)` | `CONFIG_SWEETEACCES` |  |
| `sweetepoch` | K | `(patch)`, `starlte_rtc.c` | `CONFIG_SWEETEPOCH` |  |
| `sweetfast` | K | `(patch)` | `CONFIG_SWEETFAST` |  |
| `sweetfb_align` | K | `(patch)` | `CONFIG_SWEETFB_ALIGN` |  |
| `sweetfb_cav` | K | `(patch)` | `CONFIG_SWEETFB_CAV` |  |
| `sweetfb_dpp` | K | `(patch)`, `starlte_warm.c` | `CONFIG_SWEETFB_DPP` |  |
| `sweetfb_fadeoff` | K | `(patch)` | `CONFIG_SWEETFB_FADEOFF` |  |
| `sweetfb_frameinfo` | K | `(patch)` | `CONFIG_SWEETFB_FRAMEINFO` |  |
| `sweetfb_layerlog` | K | `(patch)` | `CONFIG_SWEETFB_LAYERLOG` |  |
| `sweetfb_layers` | K | `(patch)` | `CONFIG_SWEETFB_LAYERS` |  |
| `sweetfb_lock` | K | `(patch)` | `CONFIG_SWEETFB_LOCK` |  |
| `sweetfb_lockblank` | K | `(patch)` | `CONFIG_SWEETFB_LOCKBLANK` |  |
| `sweetfb_nowait` | K | `(patch)` | `CONFIG_SWEETFB_NOWAIT` |  |
| `sweetfb_prof` | K | `(patch)` | `CONFIG_SWEETFB_PROF` |  |
| `sweetfb_rate` | K | `(patch)` | `CONFIG_SWEETFB_RATE` |  |
| `sweetfb_trace` | K | `(patch)` | `CONFIG_SWEETFB_TRACE` |  |
| `sweetfg` | K | `(patch)` | `CONFIG_SWEETFG` |  |
| `sweethalt` | K | `(patch)`, `starlte_reboot.c` | `CONFIG_SWEETHALT` |  |
| `sweethwdog` | K | `(patch)` | `CONFIG_SWEETHWDOG` |  |
| `sweetinject` | K | `(patch)`, `sweet_amfi.c` | `CONFIG_SWEETINJECT` |  |
| `sweetiolog` | K | `(patch)` | `CONFIG_SWEETIOLOG` |  |
| `sweetmanifest` | K | `(patch)` | `CONFIG_SWEETMANIFEST` |  |
| `sweetmemscale` | K | `(patch)` | `CONFIG_SWEETMEMSCALE` |  |
| `sweetmsg` | K | `(patch)` | `CONFIG_SWEETMSG` |  |
| `sweetnull` | K | `(patch)` | `CONFIG_SWEETNULL` |  |
| `sweetpanic` | K | `(patch)` | `CONFIG_SWEETPANIC` |  |
| `sweetprof_us` | K | `(patch)`, `sweet_prof.c` | `CONFIG_SWEETPROF_US` |  |
| `sweetquiet` | K | `(patch)` | `CONFIG_SWEETQUIET` |  |
| `sweetreboot` | K | `(patch)`, `herolte_log.c`, `herolte_ufs.c`, `starlte_reboot.c` | `CONFIG_SWEETREBOOT` |  |
| `sweetsample` | K | `(patch)`, `sweet_sample.c` | `CONFIG_SWEETSAMPLE` |  |
| `sweetscan` | K | `(patch)` | `CONFIG_SWEETSCAN` |  |
| `sweetsleep` | K | `(patch)`, `sweet_suspend.c` | `CONFIG_SWEETSLEEP` |  |
| `sweetsurfattach` | K | `(patch)` | `CONFIG_SWEETSURFATTACH` |  |
| `sweetsurfbook` | K | `(patch)` | `CONFIG_SWEETSURFBOOK` |  |
| `sweetsurfcomp` | K | `(patch)` | `CONFIG_SWEETSURFCOMP` |  |
| `sweetsurfdim` | K | `(patch)` | `CONFIG_SWEETSURFDIM` |  |
| `sweetswipe` | K | `(patch)`, `starlte_touch.c` | `CONFIG_SWEETSWIPE` |  |
| `sweetsyscfg` | K | `(patch)` | `CONFIG_SWEETSYSCFG` |  |
| `sweettrace` | K | `(patch)` | `CONFIG_SWEETTRACE` |  |
| `sweettracename` | K | `(patch)` | `CONFIG_SWEETTRACENAME` |  |
| `sweetucache` | K | `(patch)` | `CONFIG_SWEETUCACHE` |  |
| `sweetvcat` | K | `(patch)` | `CONFIG_SWEETVCAT` |  |
| `sweetwdog` | K | `(patch)`, `starlte_reboot.c` | `CONFIG_SWEETWDOG` |  |
| `sweetwdogrec` | K | `(patch)` | `CONFIG_SWEETWDOGREC` |  |
| `syssleep` | K | `(patch)` | `CONFIG_SYSSLEEP` |  |
| `thermgov` | K | `(patch)` | `CONFIG_THERMGOV` |  |
| `thermgov_batt` | K | `(patch)` | `CONFIG_THERMGOV_BATT` |  |
| `thermgov_dwell` | K | `(patch)` | `CONFIG_THERMGOV_DWELL` |  |
| `thermgov_failsafe` | K | `(patch)` | `CONFIG_THERMGOV_FAILSAFE` |  |
| `thermgov_filter` | K | `(patch)` | `CONFIG_THERMGOV_FILTER` |  |
| `thermgov_hold` | K | `(patch)` | `CONFIG_THERMGOV_HOLD` |  |
| `thermgov_hyst` | K | `(patch)` | `CONFIG_THERMGOV_HYST` |  |
| `thermgov_park` | K | `(patch)` | `CONFIG_THERMGOV_PARK` |  |
| `thermgov_trips` | K | `(patch)` | `CONFIG_THERMGOV_TRIPS` |  |
| `ufshb` | K | `(patch)` | `CONFIG_UFSHB` |  |
| `ufsprobe` | K | `(patch)` | `CONFIG_UFSPROBE` |  |
| `ui_cpu0` | K | `(patch)` | `CONFIG_UI_CPU0` |  |
| `vm-swapin-io` | K | `(patch)` | `CONFIG_VM_SWAPIN_IO` |  |
| `wlinner` | K | `(patch)` | `CONFIG_WLINNER` |  |

## Debugging (9)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `ksample` | K | `user_exception_trace.c` | `CONFIG_KSAMPLE` |  |
| `ksample_us` | K | `user_exception_trace.c` | `CONFIG_KSAMPLE_US` |  |
| `systrace` | K | `hakios.exec.c`, `hakios.systrace.c`, `user_exception_trace.c` | `CONFIG_SYSTRACE` |  |
| `ustacks` | K | `user_exception_trace.c` | `CONFIG_USTACKS` |  |
| `ustacks_at` | K | `user_exception_trace.c` | `CONFIG_USTACKS_AT` |  |
| `ustacks_count` | K | `user_exception_trace.c` | `CONFIG_USTACKS_COUNT` |  |
| `ustacks_ms` | K | `user_exception_trace.c` | `CONFIG_USTACKS_MS` |  |
| `ustacks_threads` | K | `user_exception_trace.c` | `CONFIG_USTACKS_THREADS` |  |
| `ustacks_tname` | K | `user_exception_trace.c` | `CONFIG_USTACKS_TNAME` |  |

## Loader (13)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `adt_layer` | L | `loader.c` | `CONFIG_ADT_LAYER` |  |
| `baseband` | L | `loader.c` | `CONFIG_BASEBAND` |  |
| `core0` | KL | `loader.c`, `psci_smp.c` | `CONFIG_CORE0` |  |
| `core1` | L | `loader.c` | `CONFIG_CORE1` |  |
| `cpumask` | L | `loader.c` | `CONFIG_CPUMASK` |  |
| `cpus` | KL | `SweetCPU.cpp`, `loader.c` | `CONFIG_CPUS` |  |
| `gamut` | L | `loader.c` | `CONFIG_GAMUT` |  |
| `lga_camera` | KL | `hakios.lga_camera.c`, `loader.c` | `CONFIG_LGA_CAMERA` |  |
| `recovery` | L | `loader.c`, `wdt_exynos.c` | `CONFIG_RECOVERY` |  |
| `serial` | L | `loader.c` | `CONFIG_SERIAL` |  |
| `splash` | KL | `loader.c`, `scion_splash.c` | `CONFIG_SPLASH` |  |
| `ufs_probe` | L | `loader.c` | `CONFIG_UFS_PROBE` |  |
| `ufs_write_guid` | L | `loader.c` | `CONFIG_UFS_WRITE_GUID` |  |

## User space (409)

| Argument | Layer | Read by | Configuration | Set by |
|---|---|---|---|---|
| `a5fb_hz` | K | `SweetFramebuffer.cpp` | `CONFIG_A5FB_HZ` |  |
| `a5fb_noconsole` | K | `SweetFramebuffer.cpp` | `CONFIG_A5FB_NOCONSOLE` |  |
| `a5fb_perf` | K | `SweetFramebuffer.cpp` | `CONFIG_A5FB_PERF` |  |
| `a5gpu` | K | `A5XELTEGPU.cpp` | `CONFIG_A5GPU` |  |
| `a5keys` | K | `a5xelte_keys.c` | `CONFIG_A5KEYS` |  |
| `a5log` | K | `a5xelte_emmc.c` | `CONFIG_A5LOG` |  |
| `a5touchbus` | K | `a5xelte_touch.c` | `CONFIG_A5TOUCHBUS` |  |
| `a5touchlog` | K | `a5xelte_touch.c` | `CONFIG_A5TOUCHLOG` |  |
| `a5touchprobe` | K | `a5xelte_touch.c` | `CONFIG_A5TOUCHPROBE` |  |
| `abox_call_dvfs` | K | `hakios.abox_fw.h` | `CONFIG_ABOX_CALL_DVFS` |  |
| `abox_call_mix` | K | `hakios.abox_fw.h` | `CONFIG_ABOX_CALL_MIX` |  |
| `aks_default_class` | K | `0026-stage-hfs.patch` | `CONFIG_AKS_DEFAULT_CLASS` |  |
| `aks_verbose` | K | `0026-stage-hfs.patch` | `CONFIG_AKS_VERBOSE` |  |
| `amp` | K | `starlte_amp.c` | `CONFIG_AMP` |  |
| `amp_down` | K | `starlte_amp.c` | `CONFIG_AMP_DOWN` |  |
| `anim_max` | U | `inject_sb.c` | `CONFIG_ANIM_MAX` |  |
| `applog` | K | `hakios.exec.c` | `CONFIG_APPLOG` |  |
| `applog_name` | K | `hakios.exec.c` | `CONFIG_APPLOG_NAME` |  |
| `autounlock` | U | `inject_sb.c` | `CONFIG_AUTOUNLOCK` |  |
| `bb_mg` | U | `sbmg.c` | `CONFIG_BB_MG` |  |
| `brightness_bridge` | U | `inject_sb.c` | `CONFIG_BRIGHTNESS_BRIDGE` |  |
| `bt` | K | `hakios.bcm4361_bt.c`, `hakios.bt.c` | `CONFIG_BT` |  |
| `bt_addr` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_ADDR` |  |
| `bt_addr_efs` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_ADDR_EFS` |  |
| `bt_again` | K | `hakios.bt.c` | `CONFIG_BT_AGAIN` |  |
| `bt_baud` | K | `hakios.bcm_bt.c` | `CONFIG_BT_BAUD` |  |
| `bt_census` | K | `hakios.bcm_bt_kctl.c` | `CONFIG_BT_CENSUS` |  |
| `bt_expander_reset` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_EXPANDER_RESET` |  |
| `bt_hcd` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_HCD` |  |
| `bt_hcd_wait` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_HCD_WAIT` |  |
| `bt_keep` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_KEEP` |  |
| `bt_module` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_MODULE` |  |
| `bt_otp_wait` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_OTP_WAIT` |  |
| `bt_scan` | K | `hakios.bcm_bt.c` | `CONFIG_BT_SCAN` |  |
| `bt_sco` | K | `hakios.bcm_bt.c` | `CONFIG_BT_SCO` |  |
| `bt_trace` | K | `hakios.bcm_bt_trace.c` | `CONFIG_BT_TRACE` |  |
| `bt_tty` | K | `hakios.bcm_bt.c` | `CONFIG_BT_TTY` |  |
| `bt_uart_mhz` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_UART_MHZ` |  |
| `bt_vendor` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_VENDOR` |  |
| `bt_vendor_part` | K | `hakios.bcm4361_bt.c` | `CONFIG_BT_VENDOR_PART` |  |
| `bt_vsc` | K | `hakios.bcm_bt_host.c`, `hakios.bcm_bt_kctl.c` | `CONFIG_BT_VSC` |  |
| `bt_vsc_ok` | K | `hakios.bcm_bt_kctl.c` | `CONFIG_BT_VSC_OK` |  |
| `bus_log` | K | `hakios.exynos_acpm.c` | `CONFIG_BUS_LOG` |  |
| `bus_mask` | K | `hakios.exynos_acpm.c` | `CONFIG_BUS_MASK` |  |
| `bus_max` | K | `hakios.exynos_acpm.c` | `CONFIG_BUS_MAX` |  |
| `bus_mif_delay` | K | `hakios.exynos_acpm.c` | `CONFIG_BUS_MIF_DELAY` |  |
| `ca_metallib` | U | `inject.c` | `CONFIG_CA_METALLIB` |  |
| `ca_prof` | U | `HakiosMetalCA.m` | `CONFIG_CA_PROF` |  |
| `ca_vbl` | U | `inject.c` | `CONFIG_CA_VBL` |  |
| `caenv` | U | `inject.c`, `inject_sb.c` | `CONFIG_CAENV` |  |
| `cam_af` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF` |  |
| `cam_af_coarse` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_COARSE` |  |
| `cam_af_drop` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_DROP` |  |
| `cam_af_fine` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_FINE` |  |
| `cam_af_hi` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_HI` |  |
| `cam_af_lo` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_LO` |  |
| `cam_af_pos` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_POS` |  |
| `cam_af_settle` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_SETTLE` |  |
| `cam_af_walk` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_WALK` |  |
| `cam_af_win` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_WIN` |  |
| `cam_af_x` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_X` |  |
| `cam_af_y` | K | `hakios.ak737x.c` | `CONFIG_CAM_AF_Y` |  |
| `cam_clean` | U | `camera_tuning.c` | `CONFIG_CAM_CLEAN` |  |
| `cam_colour` | U | `camera_tuning.c` | `CONFIG_CAM_COLOUR` |  |
| `cam_colour_any` | U | `camera_colour.c` | `CONFIG_CAM_COLOUR_ANY` |  |
| `cam_fast` | U | `camera_tuning.c` | `CONFIG_CAM_FAST` |  |
| `cam_front_af` | U | `inject_media.c` | `CONFIG_CAM_FRONT_AF` |  |
| `cam_fusion` | U | `camera_stills.c` | `CONFIG_CAM_FUSION` |  |
| `cam_idle_stop` | U | `camera_device.c` | `CONFIG_CAM_IDLE_STOP` |  |
| `cam_metal` | U | `camera_device.c`, `camera_metal.c` | `CONFIG_CAM_METAL` |  |
| `cam_pace` | U | `camera_device.c` | `CONFIG_CAM_PACE` |  |
| `cam_rear` | K | `hakios.exynos_camera_rear.c` | `CONFIG_CAM_REAR` |  |
| `cam_rear_addr` | K | `hakios.exynos_camera_rear.c` | `CONFIG_CAM_REAR_ADDR` |  |
| `cam_rear_ap` | K | `hakios.exynos_camera_rear.c` | `CONFIG_CAM_REAR_AP` |  |
| `cam_rear_ois` | K | `hakios.exynos_camera_rear.c` | `CONFIG_CAM_REAR_OIS` |  |
| `cam_rear_ois_mode` | K | `hakios.exynos_camera_rear.c` | `CONFIG_CAM_REAR_OIS_MODE` |  |
| `cam_s9_af` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_AF` |  |
| `cam_s9_rear` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR` |  |
| `cam_s9_rear_bayer` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_BAYER` |  |
| `cam_s9_rear_exp` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_EXP` |  |
| `cam_s9_rear_ispdiv` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_ISPDIV` |  |
| `cam_s9_rear_probe` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_PROBE` |  |
| `cam_s9_rear_tp` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_REAR_TP` |  |
| `cam_s9_tele` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE` |  |
| `cam_s9_tele_bayer` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE_BAYER` |  |
| `cam_s9_tele_exp` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE_EXP` |  |
| `cam_s9_tele_probe` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE_PROBE` |  |
| `cam_s9_tele_tp` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE_TP` |  |
| `cam_s9_tele_turn` | K | `hakios.exynos_camera_star2.c` | `CONFIG_CAM_S9_TELE_TURN` |  |
| `cam_still10` | U | `camera_refuse.c` | `CONFIG_CAM_STILL10` |  |
| `cam_trace` | U | `camera_trace.c` | `CONFIG_CAM_TRACE` |  |
| `cam_upstream` | U | `camera_device.c` | `CONFIG_CAM_UPSTREAM` |  |
| `camtl` | U | `hakios_metal_shown.c`, `inject.c` | `CONFIG_CAMTL` |  |
| `cc_fade` | U | `inject_sb.c` | `CONFIG_CC_FADE` |  |
| `cohtest` | K | `hakios.exynos_m3.c` | `CONFIG_COHTEST` |  |
| `cohtest_delay` | K | `hakios.exynos_m3.c` | `CONFIG_COHTEST_DELAY` |  |
| `console_quiet` | K | `1003-avf-console-quiet.patch` | `CONFIG_CONSOLE_QUIET` |  |
| `cow_mb` | K | `hakios.overlay_dev.c` | `CONFIG_COW_MB` |  |
| `cp` | K | `hakios.shannon.c` | `CONFIG_CP` |  |
| `cp_act` | K | `hakios.shannon.c` | `CONFIG_CP_ACT` |  |
| `cp_apn` | K | `hakios.shannon.c` | `CONFIG_CP_APN` |  |
| `cp_cid` | K | `hakios.shannon.c` | `CONFIG_CP_CID` |  |
| `cp_delay` | K | `hakios.shannon.c` | `CONFIG_CP_DELAY` |  |
| `cp_ds` | K | `hakios.shannon.c` | `CONFIG_CP_DS` |  |
| `cp_gq` | K | `hakios.shannon.c` | `CONFIG_CP_GQ` |  |
| `cp_iaa` | K | `hakios.shannon.c` | `CONFIG_CP_IAA` |  |
| `cp_if` | K | `hakios.shannon.c` | `CONFIG_CP_IF` |  |
| `cp_if_kb` | K | `hakios.shannon.c` | `CONFIG_CP_IF_KB` |  |
| `cp_mds` | K | `hakios.shannon.c` | `CONFIG_CP_MDS` |  |
| `cp_nv` | K | `hakios.shannon.c` | `CONFIG_CP_NV` |  |
| `cp_ping` | K | `hakios.shannon.c` | `CONFIG_CP_PING` |  |
| `cp_pre` | K | `hakios.shannon.c` | `CONFIG_CP_PRE` |  |
| `cp_ps` | K | `hakios.shannon.c` | `CONFIG_CP_PS` |  |
| `cp_rev` | K | `hakios.shannon.c` | `CONFIG_CP_REV` |  |
| `cp_rfs` | K | `hakios.shannon.c` | `CONFIG_CP_RFS` |  |
| `cp_route` | K | `hakios.shannon.c` | `CONFIG_CP_ROUTE` |  |
| `cp_sim` | K | `hakios.shannon.c` | `CONFIG_CP_SIM` |  |
| `cp_sms` | K | `hakios.shannon.c` | `CONFIG_CP_SMS` |  |
| `cp_vdp` | K | `hakios.shannon.c` | `CONFIG_CP_VDP` |  |
| `cp_vss` | K | `hakios.shannon.c` | `CONFIG_CP_VSS` |  |
| `cp_wait` | K | `hakios.shannon.c` | `CONFIG_CP_WAIT` |  |
| `cp_warm` | K | `hakios.shannon.c` | `CONFIG_CP_WARM` |  |
| `cpufreq_gov_big_dual` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_DUAL` |  |
| `cpufreq_gov_big_max` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_MAX` |  |
| `cpufreq_gov_big_min` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_MIN` |  |
| `cpufreq_gov_big_oc` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_OC` |  |
| `cpufreq_gov_big_quad` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_QUAD` |  |
| `cpufreq_gov_big_single` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_BIG_SINGLE` |  |
| `cpufreq_gov_dark_window` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_DARK_WINDOW` |  |
| `cpufreq_gov_lit_dark` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_LIT_DARK` |  |
| `cpufreq_gov_lit_max` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_LIT_MAX` |  |
| `cpufreq_gov_lit_min` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_LIT_MIN` |  |
| `cpufreq_gov_log` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_LOG` |  |
| `cpufreq_gov_ms` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_GOV_MS` |  |
| `cpufreq_ocp` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_OCP` |  |
| `cpufreq_ocp_regs` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_OCP_REGS` |  |
| `cpufreq_video_big` | K | `hakios.exynos_cpufreq.c` | `CONFIG_CPUFREQ_VIDEO_BIG` |  |
| `cs_relax_platform_task_ports` | K | `1002-avf-security-level.patch` | `CONFIG_CS_RELAX_PLATFORM_TASK_PORTS` |  |
| `decmpfs_lz4` | K | `decmpfs_lz4.c` | `CONFIG_DECMPFS_LZ4` |  |
| `disp_idle_hz` | K | `hakios.disp_core.c` | `CONFIG_DISP_IDLE_HZ` |  |
| `disp_idle_ms` | K | `hakios.disp_core.c` | `CONFIG_DISP_IDLE_MS` |  |
| `disp_scanout` | K | `hakios.disp_core.c` | `CONFIG_DISP_SCANOUT` |  |
| `dl_max` | U | `inject_sb.c` | `CONFIG_DL_MAX` |  |
| `dpu_probe` | K | `hakios.exynos_dpu.c` | `CONFIG_DPU_PROBE` |  |
| `emmcroot` | K | `a5xelte_emmc.c` | `CONFIG_EMMCROOT` |  |
| `emmcwrite` | K | `a5xelte_emmc.c` | `CONFIG_EMMCWRITE` |  |
| `fb_psr` | K | `hakios.exynos_dpu.c` | `CONFIG_FB_PSR` |  |
| `fp_s9` | K | `hakios.exynos_iris.c` | `CONFIG_FP_S9` |  |
| `gl` | U | `inject.c`, `inject_sb.c` | `CONFIG_GL` |  |
| `glcompile` | U | `inject.c` | `CONFIG_GLCOMPILE` |  |
| `glno` | U | `inject.c` | `CONFIG_GLNO` |  |
| `glsb3` | U | `inject.c` | `CONFIG_GLSB3` |  |
| `glyes` | U | `inject.c` | `CONFIG_GLYES` |  |
| `gov_boost_big` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_BOOST_BIG` |  |
| `gov_boost_lit` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_BOOST_LIT` |  |
| `gov_boost_ms` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_BOOST_MS` |  |
| `gov_down` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_DOWN` |  |
| `gov_frame_big` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_FRAME_BIG` |  |
| `gov_frame_ms` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_FRAME_MS` |  |
| `gov_policy` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_POLICY` |  |
| `gov_stat` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_STAT` |  |
| `gov_target` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_TARGET` |  |
| `gov_wake` | K | `hakios.exynos_cpufreq.c` | `CONFIG_GOV_WAKE` |  |
| `gpu3d` | K | `hakios.vgpu3d_xnu.c` | `CONFIG_GPU3D` |  |
| `gpu3d_size` | K | `hakios.vgpu3d_xnu.c` | `CONFIG_GPU3D_SIZE` |  |
| `hakios_dev_strict` | K | `hakios.dev_strict.h` | `CONFIG_HAKIOS_DEV_STRICT` |  |
| `haptics_boost_hold` | K | `starlte_haptic.c` | `CONFIG_HAPTICS_BOOST_HOLD` |  |
| `haptics_max` | K | `starlte_haptic.c` | `CONFIG_HAPTICS_MAX` |  |
| `haptics_ms` | K | `starlte_haptic.c` | `CONFIG_HAPTICS_MS` |  |
| `herofg` | K | `herolte_battery.c` | `CONFIG_HEROFG` |  |
| `herogpu` | K | `herolte_gpu.c` | `CONFIG_HEROGPU` |  |
| `herolog` | K | `herolte_log.c`, `herolte_ufs.c` | `CONFIG_HEROLOG` |  |
| `herotouch` | K | `herolte_touch.c` | `CONFIG_HEROTOUCH` |  |
| `herotouchslow` | K | `herolte_touch.c` | `CONFIG_HEROTOUCHSLOW` |  |
| `hevcenc` | U | `hevcenc27.c` | `CONFIG_HEVCENC` |  |
| `hfs_corruption_panics` | K | `0026-stage-hfs.patch`, `sweet_hfs_iokit.c` | `CONFIG_HFS_CORRUPTION_PANICS` |  |
| `hidq_force_usage_pair` | K | `IOHIDEventServiceUserClient.cpp` | `CONFIG_HIDQ_FORCE_USAGE_PAIR` |  |
| `hidq_no_full_msg` | K | `IOHIDEventServiceQueue.cpp` | `CONFIG_HIDQ_NO_FULL_MSG` |  |
| `hidq_size` | K | `IOHIDEventServiceUserClient.cpp` | `CONFIG_HIDQ_SIZE` |  |
| `ioaes` | K | `MiniIOAESAccelerator.cpp` | `CONFIG_IOAES` |  |
| `iris_s9` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9` |  |
| `iris_s9_exp` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9_EXP` |  |
| `iris_s9_gain` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9_GAIN` |  |
| `iris_s9_ispdiv` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9_ISPDIV` |  |
| `iris_s9_ms` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9_MS` |  |
| `iris_s9_smc` | K | `hakios.exynos_iris.c` | `CONFIG_IRIS_S9_SMC` |  |
| `isa_floor` | K | `hakios_commpage.h` | `CONFIG_ISA_FLOOR` |  |
| `keystore_entcheck` | K | `MiniAppleKeyStore.cpp` | `CONFIG_KEYSTORE_ENTCHECK` |  |
| `keystore_kdf_kib` | K | `MiniAppleKeyStore.cpp` | `CONFIG_KEYSTORE_KDF_KIB` |  |
| `keystore_real` | K | `MiniAppleKeyStore.cpp` | `CONFIG_KEYSTORE_REAL` |  |
| `lga_bt` | K | `hakios.lga_bt.c` | `CONFIG_LGA_BT` |  |
| `lga_bt_alone` | K | `hakios.lga_bt.c` | `CONFIG_LGA_BT_ALONE` |  |
| `lga_bt_power` | K | `hakios.lga_bt.c`, `hakios.lga_cpm.c` | `CONFIG_LGA_BT_POWER` |  |
| `lga_cam` | K | `hakios.lga_camera.c` | `CONFIG_LGA_CAM` |  |
| `lga_cam_factory` | K | `hakios.lga_cam_factory.c` | `CONFIG_LGA_CAM_FACTORY` |  |
| `lga_cam_full` | K | `hakios.lga_cam_live.c` | `CONFIG_LGA_CAM_FULL` |  |
| `lga_cam_power` | K | `hakios.lga_cpm.c` | `CONFIG_LGA_CAM_POWER` |  |
| `lga_cam_smmu` | K | `hakios.lga_cam_fe.c` | `CONFIG_LGA_CAM_SMMU` |  |
| `lga_cam_tele` | K | `hakios.lga_cam_live.c` | `CONFIG_LGA_CAM_TELE` |  |
| `lga_cam_test` | K | `hakios.lga_cam_capture.c` | `CONFIG_LGA_CAM_TEST` |  |
| `lga_display` | K | `hakios.lga_dpu.c` | `CONFIG_LGA_DISPLAY` |  |
| `lga_dpu` | K | `hakios.lga_dpu.c` | `CONFIG_LGA_DPU` |  |
| `lga_fb_dump` | K | `hakios.lga_dpu.c` | `CONFIG_LGA_FB_DUMP` |  |
| `lga_flash` | K | `hakios.lga_flash.c` | `CONFIG_LGA_FLASH` |  |
| `lga_flash_ma` | K | `hakios.lga_flash.c` | `CONFIG_LGA_FLASH_MA` |  |
| `lga_flash_max_s` | K | `hakios.lga_flash.c` | `CONFIG_LGA_FLASH_MAX_S` |  |
| `lga_flash_ms` | K | `hakios.lga_flash.c` | `CONFIG_LGA_FLASH_MS` |  |
| `lga_gpio` | K | `hakios.lga_gpio.c` | `CONFIG_LGA_GPIO` |  |
| `lga_gpu` | K | `hakios.lga_gpu.c` | `CONFIG_LGA_GPU` |  |
| `lga_gsa` | K | `hakios.lga_gsa.c` | `CONFIG_LGA_GSA` |  |
| `lga_i2c` | K | `hakios.lga_i2c.c` | `CONFIG_LGA_I2C` |  |
| `lga_kick` | K | `hakios.lga_dpu.c` | `CONFIG_LGA_KICK` |  |
| `lga_lens` | K | `hakios.lga_cam_lens.c` | `CONFIG_LGA_LENS` |  |
| `lga_panel` | K | `hakios.lga_panel.c` | `CONFIG_LGA_PANEL` |  |
| `lga_panel_brightness` | K | `hakios.lga_panel.c` | `CONFIG_LGA_PANEL_BRIGHTNESS` |  |
| `lga_panel_dsi` | K | `hakios.lga_panel.c` | `CONFIG_LGA_PANEL_DSI` |  |
| `lga_panel_hz` | K | `hakios.lga_panel.c` | `CONFIG_LGA_PANEL_HZ` |  |
| `lga_panel_kind` | K | `hakios.lga_panel.c` | `CONFIG_LGA_PANEL_KIND` |  |
| `lga_pcie` | K | `hakios.lga_pcie.c` | `CONFIG_LGA_PCIE` |  |
| `lga_pcie_port` | K | `hakios.lga_pcie.c` | `CONFIG_LGA_PCIE_PORT` |  |
| `lga_restart` | K | `hakios.lga_restart.c` | `CONFIG_LGA_RESTART` |  |
| `lga_restart_after` | K | `hakios.lga_restart.c` | `CONFIG_LGA_RESTART_AFTER` |  |
| `lga_restart_panic` | K | `hakios.lga_restart.c` | `CONFIG_LGA_RESTART_PANIC` |  |
| `lga_sensors` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS` |  |
| `lga_sensors_axes` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_AXES` |  |
| `lga_sensors_chips` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_CHIPS` |  |
| `lga_sensors_mag_axes` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_MAG_AXES` |  |
| `lga_sensors_ms` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_MS` |  |
| `lga_sensors_power` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_POWER` |  |
| `lga_sensors_trace` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_TRACE` |  |
| `lga_sensors_vsync` | K | `hakios.lga_sensors.c` | `CONFIG_LGA_SENSORS_VSYNC` |  |
| `lga_spi` | K | `hakios.lga_spi.c` | `CONFIG_LGA_SPI` |  |
| `lga_spmi` | K | `hakios.lga_spmi.c` | `CONFIG_LGA_SPMI` |  |
| `lga_touch` | K | `hakios.lga_touch.c` | `CONFIG_LGA_TOUCH` |  |
| `lga_touch_trace` | K | `hakios.lga_touch.c` | `CONFIG_LGA_TOUCH_TRACE` |  |
| `lga_vpu` | K | `hakios.lga_vpu.c` | `CONFIG_LGA_VPU` |  |
| `lga_wdt` | K | `hakios.lga_wdt.c` | `CONFIG_LGA_WDT` |  |
| `lga_wdt_test` | K | `hakios.lga_wdt.c` | `CONFIG_LGA_WDT_TEST` |  |
| `lga_wifi` | K | `hakios.lga_bt.c`, `hakios.lga_wifi.c` | `CONFIG_LGA_WIFI` |  |
| `lga_wifi_coherent` | K | `hakios.lga_wifi.c` | `CONFIG_LGA_WIFI_COHERENT` |  |
| `lga_wifi_phy` | K | `hakios.lga_wifi_phone.c` | `CONFIG_LGA_WIFI_PHY` |  |
| `lga_wifi_slot` | K | `hakios.lga_abl.c` | `CONFIG_LGA_WIFI_SLOT` |  |
| `m2m` | K | `hakios.m2m_scaler.cpp` | `CONFIG_M2M` |  |
| `m2v_utrace` | U | `HakiosMetalCA.m` | `CONFIG_M2V_UTRACE` |  |
| `m3_diag` | K | `psci_smp.c` | `CONFIG_M3_DIAG` |  |
| `m3_flush` | K | `psci_smp.c` | `CONFIG_M3_FLUSH` |  |
| `m3_ids` | K | `psci_smp.c` | `CONFIG_M3_IDS` |  |
| `m3_prep` | K | `hakios.exynos_m3.c`, `hakios_arm_init.h`, `hakios_commpage.h` | `CONFIG_M3_PREP` |  |
| `max77779_s` | K | `hakios.max77779.c` | `CONFIG_MAX77779_S` |  |
| `mc_ce` | K | `0280-osfmk-minicrypto.patch`, `mc_ce.c` | `CONFIG_MC_CE` |  |
| `md0` | K | `1101-virtio-disk-as-md0.patch` | `CONFIG_MD0` |  |
| `mediamtl` | U | `inject_media.c` | `CONFIG_MEDIAMTL` |  |
| `metal_all` | U | `HakiosMetalCA.m` | `CONFIG_METAL_ALL` |  |
| `metal_defer` | U | `HakiosMetalCA.m` | `CONFIG_METAL_DEFER` |  |
| `metal_dump` | U | `HakiosMetalCA.m` | `CONFIG_METAL_DUMP` |  |
| `metal_fps` | U | `HakiosMetalCA.m` | `CONFIG_METAL_FPS` |  |
| `metal_gmem` | U | `HakiosMetalCA.m` | `CONFIG_METAL_GMEM` |  |
| `metal_gmem_draws` | U | `HakiosMetalCA.m` | `CONFIG_METAL_GMEM_DRAWS` |  |
| `metal_gmem_off` | U | `HakiosMetalCA.m` | `CONFIG_METAL_GMEM_OFF` |  |
| `metal_luma_boost` | U | `HakiosMetalCA.m` | `CONFIG_METAL_LUMA_BOOST` |  |
| `metal_m2v` | U | `HakiosMetalCA.m` | `CONFIG_METAL_M2V` |  |
| `metal_nospec` | U | `HakiosMetalCA.m` | `CONFIG_METAL_NOSPEC` |  |
| `metal_noubwc` | U | `HakiosMetalCA.m` | `CONFIG_METAL_NOUBWC` |  |
| `metal_profile` | U | `hakiosmetal_air.m` | `CONFIG_METAL_PROFILE` |  |
| `metal_skip` | U | `HakiosMetalCA.m` | `CONFIG_METAL_SKIP` |  |
| `metal_strict` | U | `HakiosMetalCA.m` | `CONFIG_METAL_STRICT` |  |
| `metal_trace` | U | `HakiosMetalCA.m` | `CONFIG_METAL_TRACE` |  |
| `metal_trace_release` | U | `HakiosMetalCA.m` | `CONFIG_METAL_TRACE_RELEASE` |  |
| `metal_watch` | U | `inject.c` | `CONFIG_METAL_WATCH` |  |
| `mfc_enc` | K | `hakios.mfc_enc.h` | `CONFIG_MFC_ENC` |  |
| `mfc_fw_part` | K | `hakios.exynos_mfc.c` | `CONFIG_MFC_FW_PART` |  |
| `mfc_int_khz` | K | `hakios.exynos_mfc.c` | `CONFIG_MFC_INT_KHZ` |  |
| `mfc_irq` | K | `hakios.exynos_mfc.c` | `CONFIG_MFC_IRQ` |  |
| `mfc_mif_khz` | K | `hakios.exynos_mfc.c` | `CONFIG_MFC_MIF_KHZ` |  |
| `mfc_zc` | K | `hakios.exynos_mfc.c` | `CONFIG_MFC_ZC` |  |
| `mif_dark` | K | `hakios.exynos_acpm.c`, `starlte_mif_dark.c` | `CONFIG_MIF_DARK` |  |
| `mif_deep` | K | `hakios.exynos_acpm.c`, `starlte_mif_dark.c` | `CONFIG_MIF_DEEP` |  |
| `passcode_debug` | U | `passcoded.m` | `CONFIG_PASSCODE_DEBUG` |  |
| `passcode_reset` | K | `MiniAppleKeyStore.cpp` | `CONFIG_PASSCODE_RESET` |  |
| `passcode_selftest` | K | `MiniAppleKeyStore.cpp` | `CONFIG_PASSCODE_SELFTEST` |  |
| `pd_off` | K | `hakios.exynos_acpm.c`, `starlte_pd_off.c` | `CONFIG_PD_OFF` |  |
| `perfctl` | K | `hakios.perfctl.c` | `CONFIG_PERFCTL` |  |
| `poster_retry` | U | `poster_retry.c` | `CONFIG_POSTER_RETRY` |  |
| `pthread_mutex_default_policy` | K | `0019-stage-libpthread.patch` | `CONFIG_PTHREAD_MUTEX_DEFAULT_POLICY` |  |
| `root_apfs` | U | `init.c` | `CONFIG_ROOT_APFS` |  |
| `rtc_pmic` | K | `hakios.s2mps18_rtc.c`, `starlte_rtc.c` | `CONFIG_RTC_PMIC` |  |
| `sb_bar` | U | `inject_sb.c` | `CONFIG_SB_BAR` |  |
| `sb_delay` | U | `inject_sb.c` |  | xl (XL_SB_DELAY) |
| `sb_fps` | U | `inject_sb.c`, `sbfps.m` | `CONFIG_SB_FPS` |  |
| `sb_keep_awake` | U | `inject_sb.c` | `CONFIG_SB_KEEP_AWAKE` |  |
| `sbc3s` | U | `sbca.c` | `CONFIG_SBC3S` |  |
| `sbmtl` | K | `StarbiteAccelerator.cpp` | `CONFIG_SBMTL` |  |
| `sboverlay` | K | `starlte_overlay.c` | `CONFIG_SBOVERLAY` |  |
| `sbprof` | U | `sbca.c` | `CONFIG_SBPROF` |  |
| `sbshot` | U | `sbca.c` | `CONFIG_SBSHOT` |  |
| `sbwarm` | U | `sbca_warmup.h` | `CONFIG_SBWARM` |  |
| `scgpu.addr` | K | `hakios.vgpu3d_xnu.c` | `CONFIG_SCGPU_ADDR` |  |
| `scgpu.size` | K | `hakios.vgpu3d_xnu.c` | `CONFIG_SCGPU_SIZE` |  |
| `scion_guard` | K | `starlte_guard.c` | `CONFIG_SCION_GUARD` |  |
| `scsnd.addr` | K | `hakios.scsnd.c` | `CONFIG_SCSND_ADDR` |  |
| `scsnd.size` | K | `hakios.scsnd.c` | `CONFIG_SCSND_SIZE` |  |
| `sdbench` | K | `starlte_sd.c` | `CONFIG_SDBENCH` |  |
| `sddiv` | K | `starlte_sd.c` | `CONFIG_SDDIV` |  |
| `sdfifo32` | K | `starlte_sd.c` | `CONFIG_SDFIFO32` |  |
| `sdhold` | K | `starlte_sd.c` | `CONFIG_SDHOLD` |  |
| `sdhs` | K | `starlte_sd.c` | `CONFIG_SDHS` |  |
| `sdlog` | K | `starlte_sd.c` | `CONFIG_SDLOG` |  |
| `sdroot` | K | `starlte_sd.c` | `CONFIG_SDROOT` |  |
| `sdrw` | K | `starlte_sd.c` | `CONFIG_SDRW` |  |
| `shub_hid` | K | `SweetHIDSensors.cpp`, `hakios.lga_sensors.c` | `CONFIG_SHUB_HID` |  |
| `siri_orb` | U | `inject_sb.c` | `CONFIG_SIRI_ORB` |  |
| `splash_lines` | K | `scion_splash.c` | `CONFIG_SPLASH_LINES` |  |
| `starcpu` | K | `starlte_acpm.c`, `starlte_touch.c` | `CONFIG_STARCPU` |  |
| `stargpu` | K | `starlte_gpu.c` | `CONFIG_STARGPU` |  |
| `starsmpprobe` | K | `starlte_smp.c` | `CONFIG_STARSMPPROBE` |  |
| `startop` | K | `starlte_smp.c` | `CONFIG_STARTOP` |  |
| `startouch` | K | `starlte_touch.c` | `CONFIG_STARTOUCH` |  |
| `startouch_ms` | K | `starlte_touch.c` | `CONFIG_STARTOUCH_MS` |  |
| `startouchpwr` | K | `starlte_touch.c` | `CONFIG_STARTOUCHPWR` |  |
| `sweet_amfi_debug` | K | `sweet_amfi.c` | `CONFIG_SWEET_AMFI_DEBUG` |  |
| `sweetafc` | K | `starlte_charger.c` | `CONFIG_SWEETAFC` |  |
| `sweetbattery` | K | `SweetBattery.cpp` | `CONFIG_SWEETBATTERY` |  |
| `sweetc2` | K | `hakios.lga_idle_guard.c`, `sweet_c2.c` | `CONFIG_SWEETC2` |  |
| `sweetc2cpu` | K | `sweet_c2.c` | `CONFIG_SWEETC2CPU` |  |
| `sweetc2delay` | K | `sweet_c2.c` | `CONFIG_SWEETC2DELAY` |  |
| `sweetc2dry` | K | `sweet_c2.c` | `CONFIG_SWEETC2DRY` |  |
| `sweetc2flags` | K | `sweet_c2.c` | `CONFIG_SWEETC2FLAGS` |  |
| `sweetc2log` | K | `sweet_c2.c` | `CONFIG_SWEETC2LOG` |  |
| `sweetc2max` | K | `sweet_c2.c` | `CONFIG_SWEETC2MAX` |  |
| `sweetchg_drain` | K | `starlte_charger.c` | `CONFIG_SWEETCHG_DRAIN` |  |
| `sweetcntfrq` | K | `sweet_cntfrq.c` | `CONFIG_SWEETCNTFRQ` |  |
| `sweetdrain` | K | `starlte_drain.c` | `CONFIG_SWEETDRAIN` |  |
| `sweetdumpfile` | K | `herolte_log.c`, `herolte_ufs.c` | `CONFIG_SWEETDUMPFILE` |  |
| `sweetfb_copythreads` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFB_COPYTHREADS` |  |
| `sweetfb_flip` | K | `SweetFramebufferFlip.h` | `CONFIG_SWEETFB_FLIP` |  |
| `sweetfb_gpu` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFB_GPU` |  |
| `sweetfb_hz` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFB_HZ` |  |
| `sweetfb_lh` | K | `SweetFramebuffer.cpp`, `SweetHID.cpp` | `CONFIG_SWEETFB_LH` |  |
| `sweetfb_lw` | K | `SweetFramebuffer.cpp`, `SweetHID.cpp` | `CONFIG_SWEETFB_LW` |  |
| `sweetfb_native` | K | `SweetFramebuffer.cpp`, `SweetHID.cpp` | `CONFIG_SWEETFB_NATIVE` |  |
| `sweetfb_noconsole` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFB_NOCONSOLE` |  |
| `sweetfb_relbuf` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFB_RELBUF` |  |
| `sweetfb_scale` | K | `SweetFramebuffer.cpp`, `SweetHID.cpp` | `CONFIG_SWEETFB_SCALE` |  |
| `sweetfbcrop` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFBCROP` |  |
| `sweetfbdump` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFBDUMP` |  |
| `sweetfbstats` | K | `SweetFramebuffer.cpp` | `CONFIG_SWEETFBSTATS` |  |
| `sweethidsys` | K | `SweetHIDSystem.cpp` | `CONFIG_SWEETHIDSYS` |  |
| `sweethidtest` | K | `SweetHID.cpp` | `CONFIG_SWEETHIDTEST` |  |
| `sweetkeys` | K | `sweet_keys.c` | `CONFIG_SWEETKEYS` |  |
| `sweetlog` | K | `sweet_ufs.c` | `CONFIG_SWEETLOG` |  |
| `sweetm3unpin` | K | `sweet_a64e.c` | `CONFIG_SWEETM3UNPIN` |  |
| `sweetspeed` | K | `sweet_a64e.c` | `CONFIG_SWEETSPEED` |  |
| `sweetsurfdbg` | K | `SweetSurface.cpp` | `CONFIG_SWEETSURFDBG` |  |
| `sweettouch` | K | `sweet_touch.c` | `CONFIG_SWEETTOUCH` |  |
| `sweettouchdelay` | K | `sweet_touch.c` | `CONFIG_SWEETTOUCHDELAY` |  |
| `sweettouchirq` | K | `sweet_touch.c` | `CONFIG_SWEETTOUCHIRQ` |  |
| `sweettouchmouse` | K | `SweetHID.cpp` | `CONFIG_SWEETTOUCHMOUSE` |  |
| `sweettouchrel` | K | `SweetHID.cpp` | `CONFIG_SWEETTOUCHREL` |  |
| `sweettouchscroll` | K | `SweetHID.cpp` | `CONFIG_SWEETTOUCHSCROLL` |  |
| `sweettouchtest` | K | `SweetHID.cpp` | `CONFIG_SWEETTOUCHTEST` |  |
| `sweetusb` | K | `sweet_usb.c` | `CONFIG_SWEETUSB` |  |
| `sweetusblog` | K | `sweet_usb.c` | `CONFIG_SWEETUSBLOG` |  |
| `sweetwarm` | K | `starlte_warm.c` | `CONFIG_SWEETWARM` |  |
| `sweetwarm_smp` | K | `starlte_warm.c` | `CONFIG_SWEETWARM_SMP` |  |
| `sweetwarmed` | K | `starlte_warm.c` | `CONFIG_SWEETWARMED` |  |
| `switcher_wallpaper` | U | `inject_sb.c` | `CONFIG_SWITCHER_WALLPAPER` |  |
| `systrace_name` | K | `hakios.systrace.c` | `CONFIG_SYSTRACE_NAME` |  |
| `tee_probe` | K | `hakios.exynos_tee.c` | `CONFIG_TEE_PROBE` |  |
| `tel_dump` | U | `telephonyd.m` | `CONFIG_TEL_DUMP` |  |
| `tel_sim` | U | `telephonyd.m` | `CONFIG_TEL_SIM` |  |
| `torch_ma` | K | `starlte_torch.c` | `CONFIG_TORCH_MA` |  |
| `touch_fault` | U | `inject.c` | `CONFIG_TOUCH_FAULT` |  |
| `touchid` | U | `touchid_settings.m` | `CONFIG_TOUCHID` |  |
| `touchid_demo` | U | `touchid_settings.m` | `CONFIG_TOUCHID_DEMO` |  |
| `trusty` | K | `hakios.trusty.c` | `CONFIG_TRUSTY` |  |
| `trusty_port` | K | `hakios.trusty.c` | `CONFIG_TRUSTY_PORT` |  |
| `tu_debug` | U | `HakiosMetalCA.m` | `CONFIG_TU_DEBUG` |  |
| `ucache_trap` | K | `hakios_arm_init.h` | `CONFIG_UCACHE_TRAP` |  |
| `ufscache` | K | `herolte_ufs.c`, `sweet_ufs.c` | `CONFIG_UFSCACHE` |  |
| `ufslogsecs` | K | `sweet_ufs.c` | `CONFIG_UFSLOGSECS` |  |
| `ufsmulti` | K | `herolte_ufs.c` | `CONFIG_UFSMULTI` |  |
| `ufsroot` | K | `herolte_ufs.c`, `sweet_ufs.c` | `CONFIG_UFSROOT` |  |
| `ufsrootlen` | K | `herolte_ufs.c` | `CONFIG_UFSROOTLEN` |  |
| `ufsrootoff` | K | `herolte_ufs.c` | `CONFIG_UFSROOTOFF` |  |
| `ufsrw` | K | `herolte_ufs.c`, `sweet_ufs.c` | `CONFIG_UFSRW` |  |
| `ufswait` | K | `herolte_ufs.c`, `sweet_ufs.c` | `CONFIG_UFSWAIT` |  |
| `ui_lite` | U | `inject_sb.c` | `CONFIG_UI_LITE` |  |
| `usb_muic` | K | `starlte_muic.c` | `CONFIG_USB_MUIC` |  |
| `var_hfs` | U | `init.c` | `CONFIG_VAR_HFS` |  |
| `var_seed` | U | `init.c` | `CONFIG_VAR_SEED` |  |
| `var_store` | U | `init.c`, `var_store.c` | `CONFIG_VAR_STORE` |  |
| `var_store_every` | U | `var_store.c` | `CONFIG_VAR_STORE_EVERY` |  |
| `vgpu_height` | K | `hakios.vgpu.c` | `CONFIG_VGPU_HEIGHT` |  |
| `vgpu_width` | K | `hakios.vgpu.c` | `CONFIG_VGPU_WIDTH` |  |
| `virtio_console` | K | `hakios.virtio_console.c` | `CONFIG_VIRTIO_CONSOLE` |  |
| `virtio_mmio` | K | `hakios.virtio.c` | `CONFIG_VIRTIO_MMIO` |  |
| `virtio_poll` | K | `hakios.virtio.c` | `CONFIG_VIRTIO_POLL` |  |
| `wallpaper_cache` | U | `inject_sb.c` | `CONFIG_WALLPAPER_CACHE` |  |
| `wallpaper_freeze` | U | `inject_sb.c` | `CONFIG_WALLPAPER_FREEZE` |  |
| `wdt` | L | `wdt_exynos.c` | `CONFIG_WDT` |  |
| `wifi_delay` | K | `starlte_wifi.c` | `CONFIG_WIFI_DELAY` |  |
| `wifi_dir` | K | `starlte_wifi.c` | `CONFIG_WIFI_DIR` |  |
| `wifi_fw` | K | `hakios.bcm4361.c` | `CONFIG_WIFI_FW` |  |
| `wifi_nvram` | K | `hakios.bcm4361.c` | `CONFIG_WIFI_NVRAM` |  |
| `wifi_reserve_mb` | K | `starlte_wifi.c` | `CONFIG_WIFI_RESERVE_MB` |  |
| `wifi_root_wait` | K | `starlte_wifi.c` | `CONFIG_WIFI_ROOT_WAIT` |  |
| `wifi_vendor` | K | `hakios.bcm4361.c` | `CONFIG_WIFI_VENDOR` |  |
| `wifi_vendor_part` | K | `hakios.bcm4361.c` | `CONFIG_WIFI_VENDOR_PART` |  |
| `xpcproxy_idversion` | K | `hakios.exec.c` | `CONFIG_XPCPROXY_IDVERSION` |  |
