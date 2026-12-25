APP_VERSION := $(shell sed -n 's/^[[:space:]]*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' package.json 2>/dev/null | head -n1)
ifeq ($(strip $(APP_VERSION)),)
APP_VERSION := 0.0.0
endif
$(LAUNCHER_OBJ): package.json
$(LAUNCHER_OBJ): private CFLAGS += -DAPP_VERSION='"$(APP_VERSION)"'
