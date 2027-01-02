# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=time-machine
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/time-machine
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Backups of Macs on a USB disk
  DEPENDS:=+libstdcpp
  USERID:=usb=1000:usb=1000
endef

define Package/time-machine/description
  Sets up a share of Samba for Time Machine and announces it in the network.
endef

define Package/time-machine/conffiles
/etc/config/time-machine
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

define Package/time-machine/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/time-machine $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/etc/init.d/time-machine $(1)/etc/init.d/
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/etc/config/time-machine $(1)/etc/config/
	$(INSTALL_DIR) $(1)/etc/hotplug.d/block
	$(INSTALL_DATA) ./files/etc/hotplug.d/block/30-time-machine $(1)/etc/hotplug.d/block/
	$(INSTALL_DIR) -m0700 $(1)/etc/time-machine
endef

$(eval $(call BuildPackage,time-machine))
