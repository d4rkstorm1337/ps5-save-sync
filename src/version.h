#ifndef PS5SYNC_VERSION_H
#define PS5SYNC_VERSION_H

#define PS5SYNC_NAME        "PS5 Save Sync"
#define PS5SYNC_VERSION     "1.0.0"
#define PS5SYNC_VERSION_STR "1.0.0"
#define PS5SYNC_BUILD       1
#define PS5SYNC_DESCRIPTION "Synchronisation locale et versionnee des sauvegardes PS4/PS5"

#define PS5SYNC_DEFAULT_PORT 8096

#if defined(NATIVE_APP) || defined(PS5SYNC_UI)
#define PS5SYNC_STATE_DIR   "/download0/ps5sync"
#else
#define PS5SYNC_STATE_DIR   "/data/ps5sync"
#endif

#define PS5SYNC_LOG_PATH    PS5SYNC_STATE_DIR "/ps5sync.log"
#define PS5SYNC_STOP_FLAG   PS5SYNC_STATE_DIR "/stop"
#define PS5SYNC_PID_PATH    PS5SYNC_STATE_DIR "/ps5sync.pid"
#define PS5SYNC_CONFIG_PATH PS5SYNC_STATE_DIR "/config.ini"
#define PS5SYNC_STATE_PATH  PS5SYNC_STATE_DIR "/state.txt"
#define PS5SYNC_REPO_DIR    PS5SYNC_STATE_DIR "/repo"
#define PS5SYNC_EXPORT_DIR  PS5SYNC_STATE_DIR "/exports"
#define PS5SYNC_DEFAULT_SAVES_ROOT "/user/home"

#define PS5SYNC_MAX_FW 0x1360FFFF

#endif
