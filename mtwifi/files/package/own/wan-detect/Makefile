# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=wan-detect
PKG_VERSION:=0.1.0
PKG_RELEASE:=2
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/wan-detect
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Finds the Ethernet port with the internet
  DEPENDS:=+libstdcpp +uci +ubus
endef

define Package/wan-detect/description
  Tests all Ethernet ports for DHCP and PPPoE and makes the one that answers
  the WAN port. For the Nokia EA0326GMP and the JDCloud RE-CP-03.
endef

define Package/wan-detect/conffiles
/etc/config/wan-detect
/etc/wan-detect/
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += -DWANDETECT_TESTS=OFF

define Package/wan-detect/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/wan-detect
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/wan-detect $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/etc/init.d/wan-detect $(1)/etc/init.d/
	$(INSTALL_CONF) ./files/etc/config/wan-detect $(1)/etc/config/
endef

$(eval $(call BuildPackage,wan-detect))
