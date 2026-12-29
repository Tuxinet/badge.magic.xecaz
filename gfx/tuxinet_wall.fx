# Tux and the nick on three badges, blue over amber over red (tools/peers.py --wall)
rate 76
image tux tux.png
image big tuxinet_big.png
image n1 tuxinet_rows1.png
image n2 tuxinet_rows2.png
image n3 tuxinet_rows3.png

# Tux spins in from far away, waddles, swings about and flies apart
view tux 1800 zoom=0.03,1 angle=-720,0
show tux 900
view tux 260 zoom=1,1 angle=0,9
view tux 260 zoom=1,1 angle=9,0
view tux 260 zoom=1,1 angle=0,-9
view tux 260 zoom=1,1 angle=-9,0
view tux 260 zoom=1,1 angle=0,9
view tux 260 zoom=1,1 angle=9,0
view tux 260 zoom=1,1 angle=0,-9
view tux 260 zoom=1,1 angle=-9,0
view tux 260 zoom=1,1 angle=0,9
view tux 260 zoom=1,1 angle=9,0
view tux 260 zoom=1,1 angle=0,-9
view tux 260 zoom=1,1 angle=-9,0
show tux 400
hinge tux 3600 angle=65 swings=2 zoom=1 dist=60 gain=1.2
show tux 700
show tux 900 glitch=3
burst tux 2200
dark 200
# the nick, three badges high, flying through a tunnel
wormhole 18900 squares=12 depth=60 curve=2 level=6 laps=2 over=big scroll=1
dark 200
# one badge after the other, then over a fire
show n1 450
show n2 450
show n3 1500
show n3 900 glitch=2
fire 6000 height=17 over=n2
dark 150
zoom n3 2600 from=0.03 to=6 turns=1 gain=1.4 twin=1
dark 300
