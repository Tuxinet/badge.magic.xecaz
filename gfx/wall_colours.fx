# For three badges in colours, blue over amber over red (tools/peers.py --wall): a night sky over a fire,
# a meteor that falls through all three and bursts, a chase from colour to colour, and a word three badges high.
# zoom=1,1.0027 is the smallest zoom step: it stays at 1, but start= only counts when the two differ
rate 76
image sky wall_sky.png
image meteor wall_meteor.png
image hit wall_hit.png
image bar wall_bar.png
image word wall_word.png

fire 12000 height=30 over=sky
dark 300
view meteor 39 zoom=1,1.0027 start=0,33
view meteor 39 zoom=1,1.0027 start=0,32
view meteor 39 zoom=1,1.0027 start=0,31
view meteor 39 zoom=1,1.0027 start=0,30
view meteor 39 zoom=1,1.0027 start=0,29
view meteor 39 zoom=1,1.0027 start=0,28
view meteor 39 zoom=1,1.0027 start=0,27
view meteor 39 zoom=1,1.0027 start=0,26
view meteor 39 zoom=1,1.0027 start=0,25
view meteor 39 zoom=1,1.0027 start=0,24
view meteor 39 zoom=1,1.0027 start=0,23
view meteor 39 zoom=1,1.0027 start=0,21
view meteor 39 zoom=1,1.0027 start=0,20
view meteor 39 zoom=1,1.0027 start=0,18
view meteor 39 zoom=1,1.0027 start=0,17
view meteor 39 zoom=1,1.0027 start=0,15
view meteor 39 zoom=1,1.0027 start=0,14
view meteor 39 zoom=1,1.0027 start=0,12
view meteor 39 zoom=1,1.0027 start=0,10
view meteor 39 zoom=1,1.0027 start=0,8
view meteor 39 zoom=1,1.0027 start=0,7
view meteor 39 zoom=1,1.0027 start=0,5
view meteor 39 zoom=1,1.0027 start=0,3
view meteor 39 zoom=1,1.0027 start=0,1
view meteor 39 zoom=1,1.0027 start=0,-1
view meteor 39 zoom=1,1.0027 start=0,-3
view meteor 39 zoom=1,1.0027 start=0,-6
view meteor 39 zoom=1,1.0027 start=0,-8
show hit 80
burst hit 2200
dark 300
view bar 400 zoom=1,1.0027 start=0,15
view bar 400 zoom=1,1.0027 start=0,0
view bar 400 zoom=1,1.0027 start=0,-15
view bar 300 zoom=1,1.0027 start=0,15
view bar 300 zoom=1,1.0027 start=0,0
view bar 300 zoom=1,1.0027 start=0,-15
view bar 220 zoom=1,1.0027 start=0,15
view bar 220 zoom=1,1.0027 start=0,0
view bar 220 zoom=1,1.0027 start=0,-15
view bar 160 zoom=1,1.0027 start=0,15
view bar 160 zoom=1,1.0027 start=0,0
view bar 160 zoom=1,1.0027 start=0,-15
view bar 120 zoom=1,1.0027 start=0,15
view bar 120 zoom=1,1.0027 start=0,0
view bar 120 zoom=1,1.0027 start=0,-15
view bar 90 zoom=1,1.0027 start=0,15
view bar 90 zoom=1,1.0027 start=0,0
view bar 90 zoom=1,1.0027 start=0,-15
view bar 70 zoom=1,1.0027 start=0,15
view bar 70 zoom=1,1.0027 start=0,0
view bar 70 zoom=1,1.0027 start=0,-15
dark 200
plasma 15840 level=0 over=word scroll=1
dark 400
