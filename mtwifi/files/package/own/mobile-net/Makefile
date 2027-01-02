# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=mobile-net
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/mobile-net
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Internet over a 4G or 5G stick
  DEPENDS:=+libstdcpp
endef

define Package/mobile-net/description
  Finds USB modems and phones, and connects modems that speak MBIM.
endef

define Package/mobile-net/conffiles
/etc/config/mobile-net
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

define Package/mobile-net/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/mobile-net $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/lib/netifd/proto
	$(INSTALL_BIN) ./files/lib/netifd/proto/mobile.sh $(1)/lib/netifd/proto/
	$(INSTALL_BIN) ./files/lib/netifd/mobile-net-event $(1)/lib/netifd/
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/etc/init.d/mobile-net $(1)/etc/init.d/
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) ./files/etc/config/mobile-net $(1)/etc/config/
	$(INSTALL_DIR) $(1)/etc/hotplug.d/net
	$(INSTALL_DATA) ./files/etc/hotplug.d/net/30-mobile-net $(1)/etc/hotplug.d/net/
endef

$(eval $(call BuildPackage,mobile-net))
