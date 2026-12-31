// Bass beats from whatever the computer is playing. Never records anything.
#pragma once
void fw_music_start(void (*beat)(float strength));   // beat runs on the main loop, strength 0..1
void fw_music_stop(void);
