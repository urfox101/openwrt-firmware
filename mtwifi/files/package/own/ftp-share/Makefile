# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=ftp-share
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/ftp-share
  SECTION:=net
  CATEGORY:=Network
  TITLE:=FTP server for the USB disks
  DEPENDS:=+libstdcpp
endef

define Package/ftp-share/description
  Gives one account access to the USB disks over FTP, and to nothing else.
endef

define Package/ftp-share/conffiles
/etc/config/ftp-share
/etc/ftp-share/
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

define Package/ftp-share/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/ftp-share $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/etc/init.d/ftp-share $(1)/etc/init.d/
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/etc/config/ftp-share $(1)/etc/config/
	$(INSTALL_DIR) -m0700 $(1)/etc/ftp-share
endef

$(eval $(call BuildPackage,ftp-share))
