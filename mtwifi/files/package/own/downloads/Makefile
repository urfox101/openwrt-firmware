# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=downloads
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/downloads
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Downloads files and torrents to a USB disk
  DEPENDS:=+libstdcpp
  USERID:=usb=1000:usb=1000
endef

define Package/downloads/description
  A queue of downloads: addresses with curl, torrents and magnet links with its
  own BitTorrent client.
endef

define Package/downloads/conffiles
/etc/config/downloads
/etc/downloads/
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

define Package/downloads/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/downloads $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/etc/init.d/downloads $(1)/etc/init.d/
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/etc/config/downloads $(1)/etc/config/
	$(INSTALL_DIR) -m0700 $(1)/etc/downloads
endef

$(eval $(call BuildPackage,downloads))
