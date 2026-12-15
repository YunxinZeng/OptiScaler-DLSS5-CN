"""Procedural brand artwork. No external resources or embedded fonts."""
import math
from PIL import Image, ImageDraw, ImageFilter

def logo():
    im=Image.new("RGBA",(256,256))
    d=ImageDraw.Draw(im)
    d.rounded_rectangle((0,0,255,255),62,fill="#102629")
    for j,color in enumerate(("#40e5ba","#8efcd4","#eaffee")):
        x=40+j*42
        y=142-j*34
        d.polygon([(x,y),(x+32,y),(x+64,y+36),(x+32,y+72),(x,y+72),(x+32,y+36)],fill=color)
    return im

def ribbon(width,height):
    w,h=width*2,height*2
    im=Image.new("RGB",(w,h),"#13242c")
    d=ImageDraw.Draw(im)
    for i in range(w):
        a=i/w
        d.line((i,0,i,h),fill=(int(19-10*a),int(35+17*a),int(45+13*a)))
    layer=Image.new("RGBA",(w,h))
    pen=ImageDraw.Draw(layer)
    for j in range(62):
        t=j/61
        xy=[]
        for k in range(241):
            x=k/240
            y=.55+.34*math.sin(x*7.8+t*2.6)+.18*math.sin(x*4+t*4.7)+.18*(t-.5)
            xy.append((int(w*(.33+.75*x)),int(h*y)))
        pen.line(xy,fill=(int(42+97*t),int(140+110*t),int(238-43*t),int(115+110*t)),width=2)
    a=Image.new("L",(w,1))
    a.putdata([int(255*max(0,min(1,(x/w-.4)*3.6))) for x in range(w)])

    from PIL import ImageChops
    glow=ImageChops.multiply(layer.getchannel("A"),a.resize((w,h)))
    im.paste((19,132,128),(0,0,w,h),glow.filter(ImageFilter.GaussianBlur(23)).point(lambda v:v//2))
    im.paste(layer,mask=glow)
    mask=Image.new("L",(w,h))
    ImageDraw.Draw(mask).rounded_rectangle((0,0,w-1,h-1),36,fill=255)
    im.putalpha(mask)
    return im.resize((width,height),Image.Resampling.LANCZOS)


