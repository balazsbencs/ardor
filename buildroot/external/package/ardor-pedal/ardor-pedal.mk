ARDOR_PEDAL_VERSION = 1.0
ARDOR_PEDAL_SITE = $(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/../..
ARDOR_PEDAL_SITE_METHOD = local
ARDOR_PEDAL_DEPENDENCIES = alsa-lib
# BUILD_SHARED_LIBS=OFF: Buildroot defaults cmake packages to shared libs,
# which builds liblvgl.so that never gets installed to the target.
ARDOR_PEDAL_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release -DARDOR_UI_BACKEND=fbdev -DBUILD_SHARED_LIBS=OFF \
	-DARDOR_BUILD_TESTS=OFF \
	-DARDOR_VERSION=$(if $(ARDOR_RELEASE_VERSION),$(ARDOR_RELEASE_VERSION),0.0.0) \
	-DARDOR_COMMIT=$(if $(ARDOR_RELEASE_COMMIT),$(ARDOR_RELEASE_COMMIT),unknown)
ifneq ($(ARDOR_FETCHCONTENT_BASE_DIR),)
ARDOR_PEDAL_CONF_OPTS += -DFETCHCONTENT_BASE_DIR=$(ARDOR_FETCHCONTENT_BASE_DIR)
endif
ifneq ($(ARDOR_FETCHCONTENT_SOURCE_DIR_MINIAUDIO),)
ARDOR_PEDAL_CONF_OPTS += -DFETCHCONTENT_SOURCE_DIR_MINIAUDIO=$(ARDOR_FETCHCONTENT_SOURCE_DIR_MINIAUDIO)
endif
ifneq ($(ARDOR_FETCHCONTENT_SOURCE_DIR_NEURALAMPMODELERCORE),)
ARDOR_PEDAL_CONF_OPTS += -DFETCHCONTENT_SOURCE_DIR_NEURALAMPMODELERCORE=$(ARDOR_FETCHCONTENT_SOURCE_DIR_NEURALAMPMODELERCORE)
endif
ifneq ($(ARDOR_FETCHCONTENT_SOURCE_DIR_LVGL),)
ARDOR_PEDAL_CONF_OPTS += -DFETCHCONTENT_SOURCE_DIR_LVGL=$(ARDOR_FETCHCONTENT_SOURCE_DIR_LVGL)
endif
ifeq ($(ARDOR_ENABLE_RUST_NAM),ON)
ARDOR_PEDAL_CONF_OPTS += -DARDOR_ENABLE_RUST_NAM=ON \
	-DARDOR_RUST_TARGET=aarch64-unknown-linux-gnu \
	-DARDOR_RUST_LINKER=$(HOST_DIR)/bin/aarch64-buildroot-linux-gnu-gcc \
	-DARDOR_RUST_CPU=cortex-a72
ifneq ($(ARDOR_RUST_TARGET_DIR),)
ARDOR_PEDAL_CONF_OPTS += -DARDOR_RUST_TARGET_DIR=$(ARDOR_RUST_TARGET_DIR)
endif
endif
ifeq ($(ARDOR_USE_CCACHE),1)
ARDOR_PEDAL_CONF_OPTS += \
	-DCMAKE_C_COMPILER_LAUNCHER=ccache \
	-DCMAKE_CXX_COMPILER_LAUNCHER=ccache
endif
# Build only the binaries installed into the device image.
ARDOR_PEDAL_MAKE_OPTS = pedal-poc ardor-splash

define ARDOR_PEDAL_INSTALL_INIT_SYSV
	$(RM) $(TARGET_DIR)/etc/init.d/S01ardor-splash
	$(INSTALL) -D -m 0755 $(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/package/ardor-pedal/S20ardor-splash \
		$(TARGET_DIR)/etc/init.d/S20ardor-splash
	$(INSTALL) -D -m 0755 $(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/package/ardor-pedal/S99ardor-pedal \
		$(TARGET_DIR)/etc/init.d/S99ardor-pedal
endef

define ARDOR_PEDAL_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/pedal-poc $(TARGET_DIR)/usr/bin/ardor-pedal
	$(INSTALL) -D -m 0644 $(ARDOR_PEDAL_SITE)/third_party/pffft/LICENSE \
		$(TARGET_DIR)/usr/share/ardor-pedal/licenses/PFFFT-LICENSE.txt
	$(INSTALL) -D -m 0755 $(@D)/ardor-splash $(TARGET_DIR)/usr/bin/ardor-splash
	$(INSTALL) -D -m 0644 $(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/package/ardor-pedal/ardor-splash-1280x720.rgb565 \
		$(TARGET_DIR)/usr/share/ardor-pedal/ardor-splash.rgb565
	$(INSTALL) -D -m 0644 $(BR2_EXTERNAL_ARDOR_PEDAL_PATH)/board/ardor-pedal/codec-zero.state \
		$(TARGET_DIR)/etc/ardor-codec-zero.state
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/opt/ardor-pedal
	# /opt/ardor-pedal is the mount point of the writable data partition, so
	# anything installed under it here is shadowed at run time and never seen.
	# Circuit tables ship on the read-only root instead; S99ardor-pedal copies
	# them into the data partition whenever one is missing.
	$(INSTALL) -D -m 0644 $(@D)/assets/wah/gcb95.wahtable \
		$(TARGET_DIR)/usr/share/ardor-pedal/assets/wah/gcb95.wahtable
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/ardor-pedal/models
	$(INSTALL) -m 0644 $(@D)/assets/nam/*.nam $(@D)/assets/nam/Clone-Overdrive-LICENSE.txt \
		$(@D)/assets/nam/README.md $(TARGET_DIR)/usr/share/ardor-pedal/models/
	$(INSTALL) -m 0644 $(@D)/assets/nam/LICENSE $(TARGET_DIR)/usr/share/ardor-pedal/models/Ardor-Demo-LICENSE.txt
	$(INSTALL) -D -m 0644 $(@D)/src/namparam/LICENSE-Gene-Ko \
		$(TARGET_DIR)/usr/share/ardor-pedal/licenses/NAM-FiLM-LICENSE.txt
endef

$(eval $(cmake-package))
