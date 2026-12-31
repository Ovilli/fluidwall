// What the login session is doing, from logind. Safe to call without logind.
#pragma once
typedef struct {
    void (*dormant)(int on);     // locked, or another session is in front (leaves 3 s late)
    void (*resumed)(void);       // woke from sleep a moment ago
} FwSessionEvents;
int fw_session_watch(const FwSessionEvents *events);   // returns whether dormant right now
int fw_on_battery(void);
