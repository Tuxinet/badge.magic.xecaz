# Doom on a badge, as a demo that plays by itself: the maze is worked out live, picture by picture.
# Holding KEY2 turns the badge off, KEY1 wakes it.
rate 50
data map1 doom_map.bin 16 16
data walk1 doom_walk1.bin 32 38
image imp1 doom_imp.png
image gun1 doom_gun.png
data map2 doom_map.bin 16 16
data walk2 doom_walk2.bin 32 35
image imp2 doom_imp.png
image gun2 doom_gun.png
image title doom_title.png
image nick doom_nick.png
show title 2200
doom map1 23808 melt=title
show nick 2200
doom map2 21504 melt=nick
dark 200
