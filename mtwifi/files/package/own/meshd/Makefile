# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=meshd
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/meshd
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=Wireless
  TITLE:=EasyMesh agent and controller for MT7981 and MT7986 with mt_wifi
  DEPENDS:=+libstdcpp +libmbedtls +nftables-json +iputils-arping +uci +ubus
endef

define Package/meshd/description
  Copies Wi-Fi settings from one device to the others, shows the topology,
  moves weak clients and connects over Wi-Fi where there is no cable.
endef

define Package/meshd/conffiles
/etc/config/meshd
/etc/meshd/
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./cmake ./include ./src $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += \
	-DMESHD_TESTS=OFF \
	-DMESHD_FETCH=OFF

define Package/meshd/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/meshd $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/usr/sbin/meshd-prepare $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/etc/init.d/meshd $(1)/etc/init.d/
	$(INSTALL_CONF) ./files/etc/config/meshd $(1)/etc/config/
endef

$(eval $(call BuildPackage,meshd))
