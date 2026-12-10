"""Render the baremetal architecture as an editable SVG and a high-res PNG."""
from pathlib import Path
from html import escape
from PIL import Image, ImageDraw, ImageFont
import math

OUT = Path(__file__).parent
W, H, SCALE = 2000, 1280, 2
im = Image.new('RGB', (W*SCALE, H*SCALE), '#ffffff')
d = ImageDraw.Draw(im)
svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">',
       '<title>GPS board baremetal firmware architecture</title>',
       '<desc>STM32F413 Cortex-M4 interrupt-assisted superloop. GNSS feeds a foreground parser and latest-fix mailbox. New GNSS epochs drive telemetry. Radio and flash logging progress independently through polled state machines.</desc>',
       '<rect width="2000" height="1280" fill="white"/>']
INK, MUTED, LINE = '#203342', '#526571', '#6c7e89'
BLUE, ORANGE, GREEN = '#eaf2fa', '#fff4e5', '#edf5ef'

def rect(x,y,w,h,fill='white',stroke=LINE,r=5):
    d.rounded_rectangle((x*SCALE,y*SCALE,(x+w)*SCALE,(y+h)*SCALE), radius=r*SCALE, fill=fill, outline=stroke, width=2)
    svg.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{fill}" stroke="{stroke}"/>')

def text(x,y,s,size=19,color=INK,bold=False,anchor='start'):
    font=ImageFont.truetype('C:/Windows/Fonts/segoeuib.ttf' if bold else 'C:/Windows/Fonts/segoeui.ttf',size*SCALE)
    d.text((x*SCALE,y*SCALE),s,font=font,fill=color,anchor={'start':'lm','middle':'mm','end':'rm'}[anchor])
    svg.append(f'<text x="{x}" y="{y}" text-anchor="{anchor}" dominant-baseline="central" font-family="Segoe UI, Arial, sans-serif" font-size="{size}" font-weight="{600 if bold else 400}" fill="{color}">{escape(s)}</text>')

def box(x,y,w,h,title,lines=(),fill='white'):
    rect(x,y,w,h,fill)
    text(x+w/2,y+29,title,21,bold=True,anchor='middle')
    for i,s in enumerate(lines): text(x+w/2,y+60+i*25,s,17,MUTED,anchor='middle')

def path(points,dash=False,both=False,color=LINE):
    for a,b in zip(points,points[1:]):
        if dash:
            length=math.dist(a,b)
            for j in range(0,int(length),12):
                t0=j/length;t1=min((j+6)/length,1)
                d.line([(int((a[0]+(b[0]-a[0])*t)*SCALE),int((a[1]+(b[1]-a[1])*t)*SCALE)) for t in (t0,t1)],fill=color,width=3)
        else: d.line([(a[0]*SCALE,a[1]*SCALE),(b[0]*SCALE,b[1]*SCALE)],fill=color,width=3)
    svg.append('<polyline points="'+' '.join(f'{x},{y}' for x,y in points)+f'" fill="none" stroke="{color}" stroke-width="1.5"'+(' stroke-dasharray="6 6"' if dash else '')+'/>')
    def head(a,b):
        ang=math.atan2(b[1]-a[1],b[0]-a[0]);back=(b[0]-10*math.cos(ang),b[1]-10*math.sin(ang))
        p=[b,(back[0]+4*math.sin(ang),back[1]-4*math.cos(ang)),(back[0]-4*math.sin(ang),back[1]+4*math.cos(ang))]
        d.polygon([(x*SCALE,y*SCALE) for x,y in p],fill=color)
        svg.append('<polygon points="'+' '.join(f'{x},{y}' for x,y in p)+f'" fill="{color}"/>')
    head(points[-2],points[-1])
    if both:head(points[1],points[0])

text(35,45,'GPS BOARD  /  BAREMETAL FIRMWARE',32,bold=True)
text(35,87,'Interrupt-assisted I/O + one cooperative foreground loop',21,MUTED)
rect(290,130,1400,1000,'#fcfdfe')
text(315,155,'STM32F413  •  Cortex-M4  •  CMSIS / direct register drivers  •  No RTOS',22,bold=True)

box(330,195,450,90,'Boot & initialization',['Clocks → UARTs → SPI / logger → GNSS → LoRa'])
box(830,195,350,90,'SysTick ISR • 1 ms',['now_ms(): freshness + timeouts'],ORANGE)
box(1280,195,320,90,'SysTick ISR • 1 ms',['now_ms(): fix age, no-lock pacing'],ORANGE)

rect(320,330,290,740,'#f6f8fa')
text(340,353,'INTERRUPTS / I/O',19,bold=True)
rect(650,330,1000,740,'white')
text(675,353,'FOREGROUND  •  while (1)  •  polling state machines',20,bold=True)

box(30,390,220,130,'Q43 GNSS',['UBX NAV-PVT','Output: 1 Hz'])
box(350,390,230,130,'UART5 IRQ',['RX ring buffer','38400 baud'],ORANGE)
box(690,390,280,150,'GNSS stream parser',['Frame + checksum checks','Usable 3D fix; new epoch','UART fault → invalidate'],BLUE)
box(1020,400,200,130,'Latest fix',['currFix + age','Foreground-owned'],BLUE)
box(1270,390,330,180,'Telemetry snapshot',['telemetry_tick(): once per new epoch','Fresh fix: age < 1500 ms','Prepare logPacket + rfPacket','No fix: NO LOCK FOUND, max 1/s'],BLUE)

box(350,640,230,130,'SPI / DMA IRQs',['DMA2: RX S0 / TX S3','Completion / error flags'],ORANGE)
box(1270,640,330,130,'LoRa state machine',['lora_poll(): configure / replies','Queue only when ready + idle','Busy tick → skip RF send'],BLUE)
box(1740,640,220,130,'RAK LoRa radio',['RUI3 AT / P2P','915 MHz → receiver'])

box(30,860,220,160,'Host console',['Commands + replies','Binary log download','115200 baud'])
box(350,860,230,160,'USART2 IRQ',['RX / TX ring buffers','PA2 TX / PA3 RX'],ORANGE)
box(690,860,260,160,'Logging control',['logging_control_poll()','BEGIN_LOG / LOG_END','STATUS / DUMP / CLEAR','Recording OFF at boot'],BLUE)
box(1000,860,270,160,'Buffered logger',['logger_poll()','8-record RAM queue','4 × 56 B records / page','CRC-protected pages'],GREEN)
box(1320,860,280,160,'Async flash + SPI',['flash_poll() + spi_poll()','SPI1 + DMA2 transfers','Program + readback verify','Polled completion / recovery'],GREEN)
box(1740,860,220,160,'W25Q256JV',['External SPI NOR','256-byte pages','Persistent GPS log'])

path([(250,455),(350,455)]);text(300,430,'UART',16,MUTED,anchor='middle')
path([(580,455),(690,455)]);text(635,430,'bytes',16,MUTED,anchor='middle')
path([(970,455),(1020,455)])
path([(1220,455),(1270,455)])
path([(1440,285),(1440,390)],True);text(1455,312,'take tick',16,MUTED)
path([(1435,570),(1435,640)]);text(1450,604,'44 B GPS / 13 B status',17,MUTED)
path([(1600,705),(1740,705)],both=True);text(1670,665,'USART1',17,MUTED,anchor='middle');text(1670,688,'IRQ + queues',15,MUTED,anchor='middle');text(1670,734,'115200 baud',15,MUTED,anchor='middle')
path([(1300,570),(1238,570),(1238,812),(1135,812),(1135,860)])
text(1218,610,'Fresh record',17,MUTED,anchor='end');text(1218,635,'+ logging enabled',17,MUTED,anchor='end')
path([(250,940),(350,940)],both=True);text(300,915,'UART',16,MUTED,anchor='middle')
path([(580,940),(690,940)],both=True);text(635,913,'bytes',16,MUTED,anchor='middle')
path([(950,940),(1000,940)],both=True)
text(975,838,'control / dump',16,MUTED,anchor='middle')
path([(1270,940),(1320,940)],both=True)
path([(1600,940),(1740,940)],both=True);text(1670,916,'SPI1',17,MUTED,anchor='middle');text(1670,965,'CS: PA4',16,MUTED,anchor='middle')
path([(580,705),(625,705),(625,1048),(1460,1048),(1460,1020)],True)
# White backing makes the label readable where it sits on the dashed connector.
rect(806,1033,449,29,'white','white',0)
text(1030,1048,'completion / error flags consumed by spi_poll()',16,MUTED,anchor='middle')
text(675,1098,'Loop order: SPI → flash → logger → console → LoRa → GNSS → consume telemetry tick → repeat',18,MUTED)

path([(35,1180),(115,1180)]);text(130,1180,'Data / commands',18,MUTED)
path([(370,1180),(450,1180)],True);text(465,1180,'Interrupt handoff',18,MUTED)
text(800,1180,'Radio busy / unavailable does not block eligible flash logging.',19,bold=True)
text(35,1220,'Source: local baremetal branch • src/main.c, timer.c, telemetry.c, gps_stream.c, lora.c, log.c, flash_mem.c',17,MUTED)
text(35,1250,'Rates shown are configured intent: the GNSS must be set to 1 Hz NAV-PVT output. LoRa sends may complete slower than the 1 Hz snapshot schedule.',17,MUTED)

svg.append('</svg>')
(OUT/'baremetal-architecture.svg').write_text('\n'.join(svg),encoding='utf-8')
im.save(OUT/'baremetal-architecture.png')
print(f'Rendered {OUT / "baremetal-architecture.svg"} and PNG ({W*SCALE} × {H*SCALE})')
