#pragma once
// Android public-storage bridge (StorageBridge.java): the firmware's
// Settings -> System -> Storage Folder row opens Android's "All files access"
// page, after which the firmware root is /sdcard/CrossPoint (shown over USB/MTP).
// Implemented in native/src/storage_bridge_android.cpp.

namespace storage_bridge {

// Opens the system All-files-access page for CrossPoint.
void openAllFilesSettings();

// JNI hooks (JNI_OnLoad in app.cpp).
void setStorageBridgeVm(void* vm);
void initStorageBridgeJni(void* env);

}  // namespace storage_bridge
