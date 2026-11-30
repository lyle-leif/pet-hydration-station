"""Create the paper figures from the current firmware's control flow."""
from pathlib import Path
from math import hypot
from html import escape
import subprocess
import shutil

from reportlab.pdfgen import canvas
from reportlab.lib.pagesizes import A4
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont

ROOT = Path(__file__).resolve().parents[2]
FIGURES = ROOT / "output/figures"
PDFS = ROOT / "output/pdf"
FIGURES.mkdir(parents=True, exist_ok=True)
PDFS.mkdir(parents=True, exist_ok=True)
pdfmetrics.registerFont(TTFont("Paper", "C:/Windows/Fonts/times.ttf"))
pdfmetrics.registerFont(TTFont("Paper-Bold", "C:/Windows/Fonts/timesbd.ttf"))
W, H = A4
PDF = PDFS / "pet-hydration-program-flow.pdf"
c = canvas.Canvas(str(PDF), pagesize=A4, pageCompression=1)
c.setTitle("Pet Hydration Station - Program Flow")
c.setAuthor("")
c.setSubject("Monitoring, refill initiation, water detection, and filling control")


class Figure:
    def __init__(self, name):
        self.name = name
        self.svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}pt" height="{H}pt" viewBox="0 0 {W} {H}">',
                    '<rect width="100%" height="100%" fill="white"/>']
        self.bounds = []

    def line(self, points, arrow=False, width=0.9, gray=0):
        c.setLineWidth(width)
        c.setStrokeGray(gray)
        p = c.beginPath()
        p.moveTo(points[0][0], H-points[0][1])
        for x, y in points[1:]:
            p.lineTo(x, H-y)
        c.drawPath(p)
        color = f'rgb({int(gray*255)},{int(gray*255)},{int(gray*255)})'
        coords = " ".join(f"{x},{y}" for x,y in points)
        self.svg.append(f'<polyline points="{coords}" fill="none" stroke="{color}" stroke-width="{width}"/>')
        if arrow:
            x,y = points[-1]
            px,py = points[-2]
            length = hypot(x-px,y-py)
            ux,uy = (x-px)/length, (y-py)/length
            bx,by = x-5.5*ux,y-5.5*uy
            self.polygon([(x,y),(bx-2.4*uy,by+2.4*ux),(bx+2.4*uy,by-2.4*ux)],fill="black",width=0.4)

    def polygon(self, points, fill="white", width=0.9):
        c.setLineWidth(width)
        c.setStrokeGray(0)
        c.setFillGray(0 if fill=="black" else 1)
        p = c.beginPath()
        p.moveTo(points[0][0],H-points[0][1])
        for x,y in points[1:]:
            p.lineTo(x,H-y)
        p.close()
        c.drawPath(p,stroke=1,fill=1)
        coords = " ".join(f"{x},{y}" for x,y in points)
        self.svg.append(f'<polygon points="{coords}" fill="{fill}" stroke="black" stroke-width="{width}"/>')

    def rectangle(self, x,y,w,h,rounded=False):
        c.setLineWidth(0.9)
        c.setStrokeGray(0)
        c.setFillGray(1)
        if rounded:
            c.roundRect(x-w/2,H-y-h/2,w,h,min(12,h/2),stroke=1,fill=1)
        else:
            c.rect(x-w/2,H-y-h/2,w,h,stroke=1,fill=1)
        radius = min(12,h/2) if rounded else 0
        self.svg.append(f'<rect x="{x-w/2}" y="{y-h/2}" width="{w}" height="{h}" rx="{radius}" fill="white" stroke="black" stroke-width="0.9"/>')
        self.bounds.append((x-w/2,y-h/2,x+w/2,y+h/2))

    def text(self,x,y,value,size=10,bold=False,align="center",leading=None,background=False):
        font = "Paper-Bold" if bold else "Paper"
        leading = leading or size*1.18
        lines = value.split("\n")
        if background:
            maxw = max(pdfmetrics.stringWidth(t,font,size) for t in lines)
            c.setFillGray(1)
            c.rect(x-maxw/2-2,H-y-size*.75,maxw+4,size*1.5,fill=1,stroke=0)
            self.svg.append(f'<rect x="{x-maxw/2-2}" y="{y-size*.75}" width="{maxw+4}" height="{size*1.5}" fill="white"/>')
        for i, text in enumerate(lines):
            baseline = y+(i-(len(lines)-1)/2)*leading+size*.32
            c.setFont(font,size)
            c.setFillGray(0)
            if align=="left":
                c.drawString(x,H-baseline,text)
            else:
                c.drawCentredString(x,H-baseline,text)
            anchor = "start" if align=="left" else "middle"
            weight = "bold" if bold else "normal"
            self.svg.append(f'<text x="{x}" y="{baseline}" text-anchor="{anchor}" font-family="Times New Roman,Times,serif" font-size="{size}" font-weight="{weight}">{escape(text)}</text>')

    def box(self,x,y,w,h,value,size=10,rounded=False):
        self.rectangle(x,y,w,h,rounded)
        assert max(pdfmetrics.stringWidth(t,"Paper",size) for t in value.split("\n")) < w-12, value
        assert len(value.split("\n"))*size*1.18 < h-4, value
        self.text(x,y,value,size)

    def decision(self,x,y,w,h,value,size=10):
        self.polygon([(x,y-h/2),(x+w/2,y),(x,y+h/2),(x-w/2,y)])
        self.bounds.append((x-w/2,y-h/2,x+w/2,y+h/2))
        lines = value.split("\n")
        for i,line in enumerate(lines):
            offset = abs((i-(len(lines)-1)/2)*size*1.18)+size*.5
            assert pdfmetrics.stringWidth(line,"Paper",size) < w*(1-2*offset/h)-4, value
        self.text(x,y,value,size)

    def connector(self,x,y,label="R",r=11):
        c.setStrokeGray(0); c.setFillGray(1); c.setLineWidth(.9)
        c.circle(x,H-y,r,fill=1,stroke=1)
        self.svg.append(f'<circle cx="{x}" cy="{y}" r="{r}" fill="white" stroke="black" stroke-width="0.9"/>')
        self.bounds.append((x-r,y-r,x+r,y+r))
        self.text(x,y,label,10,bold=True)

    def label(self,x,y,value):
        self.text(x,y,value,9,background=True)

    def header(self,title,subtitle):
        self.text(W/2,23,title,13,bold=True)
        self.text(W/2,41,subtitle,9)

    def save(self):
        for left,top,right,bottom in self.bounds:
            assert left>=14 and right<=W-14 and top>=49 and bottom<=H-30, (self.name,left,top,right,bottom)
        (FIGURES/f"{self.name}.svg").write_text("\n".join(self.svg+["</svg>"]),encoding="utf-8")
        c.showPage()


def monitoring():
    f=Figure("program-flow-monitoring")
    f.header("(a) Monitoring, safety checks, and refill initiation", "Pet hydration station - current firmware")
    # Edges are routed before shapes so each flow remains visually separate.
    for points in [
        [(300,80),(300,93)],[(300,155),(300,179)],[(94,206),(165,206)],
        [(300,233),(300,258)],[(220,289),(147,289)],[(83,317),(83,324)],
        [(300,320),(300,350)],[(220,381),(147,381)],[(83,409),(83,417)],
        [(300,412),(300,443)],[(221,470),(147,470)],[(83,495),(83,503)],
        [(300,497),(300,523)],[(379,550),(479,550)],[(300,577),(300,607)],
        [(395,641),(416,641)],[(490,676),(490,694)],
        [(300,675),(300,699)],[(300,755),(300,769)]
    ]:
        f.line(points,arrow=True)
    f.box(300,68,116,24,"Start / reset",rounded=True)
    f.box(300,124,275,62,"Close servo (0°); keep water sensor OFF.\nInitialize temperature sensor, LCD, and serial.\nSet state to IDLE.",10)
    f.polygon([(173,179),(443,179),(427,233),(157,233)])
    f.text(300,206,"Every 1 s: read temperature and filtered\nwater level; expire the retry cooldown if due.",10)
    f.connector(83,206)
    f.decision(300,289,160,62,"Temperature\nsensor valid?")
    f.box(83,289,128,56,"Close servo (0°).\nShow SENSOR ERROR.\nEnter FAULT.",9.4)
    f.connector(83,335)
    f.decision(300,381,160,62,"Retry cooldown\nstill active?")
    f.box(83,381,128,56,"Keep servo closed.\nShow NO WATER.\nEnter / remain in FAULT.",9.1)
    f.connector(83,428)
    f.decision(300,470,158,54,"State is\nFAULT?")
    f.box(83,470,128,50,"Enter IDLE; stay closed.\nEvaluate opening on\nthe next sensor cycle.",9.2)
    f.connector(83,514)
    f.decision(300,550,158,54,"Currently\nREFILLING?")
    f.connector(492,550,"B",13)
    f.decision(300,641,190,68,"Refill requested?\n(Use rules at right.)")
    f.box(490,641,148,70,"Keep servo closed.\nIf FULL, cool, and below\n70% (but above 10%),\nreturn to IDLE.",9.4)
    f.connector(490,705)
    f.box(300,727,245,56,"Open servo (180°); enter REFILLING.\nRecord starting and highest water level.\nReset water-detection and progress timers.",9.8)
    f.connector(300,780)
    # A separate rule box keeps the actual flowchart labels brief and legible.
    f.rectangle(486,376,152,232)
    f.text(486,275,"REFILL RULES",10,bold=True)
    rules=[
        "While IDLE:","L ≤ 10%, or", "T ≥ 33°C and L < 75%.","",
        "After a completed fill:","L ≤ 10%: open immediately.","Otherwise, T ≥ 33°C and", "three consecutive readings", "below 75%: open.","",
        "T = temperature (°C).", "L = water level (%).", "Faults / cooldown take priority.",
        "Hot count resets if cool, full,", "or the state changes."
    ]
    for i,line in enumerate(rules):
        f.text(418,300+i*13,line,9,align="left",bold=i in (0,4))
    for x,y,label in [(184,277,"No"),(315,335,"Yes"),(184,369,"Yes"),(314,427,"No"),
                       (184,458,"Yes"),(314,509,"No"),(430,538,"Yes"),(314,590,"No"),
                       (405,629,"No"),(315,686,"Yes")]:
        f.label(x,y,label)
    f.text(29,815,"R: service outputs, then repeat monitoring. B: continue with filling control in panel (b).",8.8,align="left")
    f.text(29,829,"Servo checks: 15 ms; LCD refresh: 250 ms; serial status follows each sensor update.",8.8,align="left")
    f.save()


def filling():
    f=Figure("program-flow-filling")
    f.header("(b) Water detection and filling control", "Run after panel (a)'s safety checks, while the program is REFILLING")
    for points in [
        [(300,81),(300,110)],[(377,141),(419,141)],[(491,169),(491,185)],
        [(300,172),(300,223)],[(390,258),(419,258)],
        [(300,293),(300,340)],[(491,284),(491,312),(300,312)],
        [(300,418),(300,463)],[(210,379),(104,379),(104,463)],
        [(104,539),(104,569)],[(300,539),(300,569)],
        [(104,627),(104,648)],[(300,627),(300,648)],
        [(32,501),(20,501),(20,738),(130,738)],
        [(383,501),(552,501),(552,738),(470,738)],
        [(300,767),(300,783)]
    ]:
        f.line(points,arrow=True)
    f.connector(300,68,"B",13)
    f.decision(300,141,154,62,"Water level\n≥ 75%?")
    f.box(491,141,144,56,"Close servo (0°).\nEnter FULL.\nDisplay CLOSE.",10)
    f.connector(491,196)
    f.decision(300,258,180,70,"Level exceeds the\nhighest level reached\nduring this fill?",9.5)
    f.box(491,258,144,52,"Update highest level.\nReset the time of\nlast filling progress.",10)
    f.decision(300,379,180,78,"Water ever detected\nduring this fill\n(at least 1%)?",10)
    f.decision(104,501,144,76,"60 s since\nopening?",10)
    f.decision(300,501,166,76,"120 s without\na new highest\nwater level?",10)
    f.box(104,598,144,58,"Keep servo OPEN.\nDisplay OPEN and\nthe live water level.",10)
    f.box(300,598,166,58,"Keep servo OPEN.\nDisplay FILLING once level\nexceeds the opening level.\nOtherwise, display OPEN.",9.5)
    f.connector(104,659)
    f.connector(300,659)
    f.box(300,738,340,58,"Close servo (0°); show NO WATER.\nEnter FAULT and start the 60 s retry cooldown.",10.5)
    f.connector(300,794)
    for x,y,label in [(399,129,"Yes"),(315,196,"No"),(405,246,"Yes"),(315,303,"No"),
                       (160,367,"No"),(315,439,"Yes"),(118,551,"No"),(315,551,"No"),
                       (27,487,"Yes"),(465,489,"Yes")]:
        f.label(x,y,label)
    f.text(29,815,"Water already present at opening counts as detected. Each new highest filtered level resets the stall timer.",8.6,align="left")
    f.text(29,829,"Level dips do not reset progress. Rising water has no overall fill-time limit. R: return to panel (a).",8.6,align="left")
    f.save()


monitoring()
filling()
c.save()

renderer=shutil.which("pdftoppm")
if not renderer:
    raise RuntimeError("pdftoppm is required for visual verification")
for number,name in [(1,"program-flow-monitoring"),(2,"program-flow-filling")]:
    subprocess.run([renderer,"-f",str(number),"-l",str(number),"-singlefile","-r","400","-png",str(PDF),str(FIGURES/name)],check=True)
print(f"Created {PDF}")
print("Created monitoring and filling figures as 400 dpi PNGs and editable SVGs.")
