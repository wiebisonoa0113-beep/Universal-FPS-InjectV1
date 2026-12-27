LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := universalfps
LOCAL_SRC_FILES := main.cpp
LOCAL_LDLIBS := -llog -ldl
LOCAL_CFLAGS := -ffunction-sections -fdata-sections
LOCAL_LDFLAGS := -Wl,--exclude-libs,ALL -Wl,--gc-sections
include $(BUILD_SHARED_LIBRARY)
