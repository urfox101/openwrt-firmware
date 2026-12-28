# SPDX-License-Identifier: Apache-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=appguard
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/appguard
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Recognises apps by the first packets of a connection
  DEPENDS:=+libstdcpp +kmod-nft-queue
endef

define Package/appguard/description
  Reads the name of the server from the start of TLS and HTTP connections that
  nftables hands over, and marks the ones a person may not use. Part of the
  parental controls, started by netguard.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./CMakeLists.txt ./src $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += -DAPPGUARD_TESTS=OFF

define Package/appguard/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/sbin/appguard $(1)/usr/sbin/
endef

$(eval $(call BuildPackage,appguard))
