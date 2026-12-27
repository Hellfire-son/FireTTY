// FireTTY icon vector primitives and ICO writer. Build on Windows with .NET Framework 4.x.
// Nominal 64-unit drawing surface; each output size is painted separately.
using System;
using System.IO;
using System.Xml;
using System.Text;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Collections.Generic;

abstract partial class Art {
    internal static readonly int[] sizes = { 16,20,24,32,40,48,64,128,256 };
    internal int size;
    internal bool tiny { get {return size<=20;} }
    internal bool small { get {return size<=32;} }
    internal bool fine { get {return size>=48;} }
    internal const string Ink="121A2B";
    internal float px { get { return 64f/size; } }
    internal double weight(double units,double minPx) {return Math.Max(units,px*minPx);}
    internal double edge { get {return weight(1.38,.67);} }
    internal double ox,oy;
    internal void at(double x,double y) {ox=x;oy=y;}
    internal static string F(double n) {return n.ToString("0.####",CultureInfo.InvariantCulture);}
    internal static Color Col(string s) {return Color.FromArgb(unchecked((int)0xff000000)|Int32.Parse(s,NumberStyles.HexNumber));}
    static PointF Pt(double x, double y) {return new PointF((float)x,(float)y);}
    Graphics graphics;
    StringBuilder svg,defs;
    int serial;
    const string ns="http://www.w3.org/2000/svg";
    internal abstract void Draw(bool configuration);

    // Fill syntax: RRGGBB, or RRGGBB-RRGGBB-... on a direction (V,H,D,A).
    internal void shape(GraphicsPath path, string fill, string stroke, double width, char dir) {
        if(ox!=0||oy!=0)using(var m=new Matrix()){m.Translate((float)ox,(float)oy);path.Transform(m);}
        var bounds=path.GetBounds();
        double margin=stroke==null?0:width/2;
        if(Math.Min(Math.Min(bounds.Left,bounds.Top),64-Math.Max(bounds.Right,bounds.Bottom))<margin-.001)
            throw new Exception(GetType().Name+" clipping "+size+" "+bounds+" stroke "+width);
        string fc="none";
        if(fill!=null){
            string[] colors=fill.Split('-');
            if(colors.Length==1) {
                fc="#"+fill;
                using(var brush=new SolidBrush(Col(fill)))graphics.FillPath(brush,path);
            } else {
                string id="g"+(++serial);
                fc="url(#"+id+")";
                PointF p=Pt(dir=='A'?bounds.Right:bounds.Left,bounds.Top);
                PointF q=Pt(dir=='V'?bounds.Left:dir=='A'?bounds.Left:bounds.Right,dir=='H'?bounds.Top:bounds.Bottom);
                var mix=new ColorBlend(colors.Length);
                defs.AppendFormat("<linearGradient id=\"{0}\" gradientUnits=\"userSpaceOnUse\" x1=\"{1}\" x2=\"{2}\" y1=\"{3}\" y2=\"{4}\">",id,F(p.X),F(q.X),F(p.Y),F(q.Y));
                for(int i=0;i<colors.Length;i++){
                    mix.Colors[i]=Col(colors[i]);
                    mix.Positions[i]=(float)i/(colors.Length-1);
                    defs.AppendFormat("<stop offset=\"{0}\" stop-color=\"#{1}\"/>",F(mix.Positions[i]),colors[i]);
                }
                defs.AppendLine("</linearGradient>");
                using(var brush=new LinearGradientBrush(p,q,mix.Colors[0],mix.Colors[colors.Length-1])){
                    brush.WrapMode=WrapMode.TileFlipXY;
                    brush.InterpolationColors=mix;
                    graphics.FillPath(brush,path);
                }
            }
        }
        if(stroke!=null)using(var pen=new Pen(Col(stroke),(float)width)) {
            pen.LineJoin=LineJoin.Round;pen.StartCap=pen.EndCap=LineCap.Round;
            graphics.DrawPath(pen,path);
        }
        svg.Append("<path d=\"");
        PointF[] pts=path.PathPoints;byte[] types=path.PathTypes;
        for(int i=0;i<pts.Length;i++){
            int t=types[i]&7;
            svg.Append(t==0?"M":t==1?"L":"C");
            for(int j=0;j<(t==3?3:1);j++){
                if(j!=0){i++;svg.Append(" ");}
                svg.Append(F(pts[i].X)+","+F(pts[i].Y));
            }
            if((types[i]&128)!=0)svg.Append("Z");
        }
        svg.AppendFormat("\" fill=\"{0}\"",fc);
        if(stroke!=null)svg.AppendFormat(" stroke=\"#{0}\" stroke-width=\"{1}\"",stroke,F(width));
        svg.AppendLine("/>");
        path.Dispose();
    }
    internal void box(double x,double y,double w,double h,double r,string fill,string line=null,double width=0,char dir='V'){
        var p=new GraphicsPath();
        if(r==0)p.AddRectangle(new RectangleF((float)x,(float)y,(float)w,(float)h));
        else {
            double k=.55228475*r;
            p.AddLine(Pt(x+r,y),Pt(x+w-r,y));
            p.AddBezier(Pt(x+w-r,y),Pt(x+w-r+k,y),Pt(x+w,y+r-k),Pt(x+w,y+r));
            p.AddLine(Pt(x+w,y+r),Pt(x+w,y+h-r));
            p.AddBezier(Pt(x+w,y+h-r),Pt(x+w,y+h-r+k),Pt(x+w-r+k,y+h),Pt(x+w-r,y+h));
            p.AddLine(Pt(x+w-r,y+h),Pt(x+r,y+h));
            p.AddBezier(Pt(x+r,y+h),Pt(x+r-k,y+h),Pt(x,y+h-r+k),Pt(x,y+h-r));
            p.AddLine(Pt(x,y+h-r),Pt(x,y+r));
            p.AddBezier(Pt(x,y+r),Pt(x,y+r-k),Pt(x+r-k,y),Pt(x+r,y));
            p.CloseFigure();
        }
        shape(p,fill,line,width,dir);
    }
    internal void rect(double x1,double y1,double x2,double y2,string fill){
        box(x1,y1,x2-x1,y2-y1,0,fill);
    }
    internal void oval(double x,double y,double w,double h,string fill,string stroke=null,double width=0){
        var p=new GraphicsPath();p.AddEllipse((float)x,(float)y,(float)w,(float)h);shape(p,fill,stroke,width,'V');
    }
    internal void polygon(string fill,string line,double width,params double[] coords){
        var p=new GraphicsPath();var pts=new PointF[coords.Length/2];
        for(int i=0;i<pts.Length;i++)pts[i]=Pt(coords[2*i],coords[2*i+1]);
        p.AddPolygon(pts);shape(p,fill,line,width,'V');
    }
    // Stroke UNDER the fill. The yellow tips must survive a 16 px raster.
    internal void flash(string fill,string line,double width,params double[] coords){
        polygon(null,line,width,coords);
        polygon(fill,null,0,coords);
        if(tiny) {
            // Keep the eye of each diagonal connected at the lowest pixel grids.
            // Grid positions of this larger, optically compensated highlight.
            bool fire=GetType().Name=="F";
            double x=GetType().Name=="D"?-.6:0;
            string warm=fire?"FFFC6A-FFA504-FF6100":"FFFE80-FFE91C";
            polygon(warm,null,0,44.5+x,12,17+x,31.9,31.7+x,31.9,17+x,46,46+x,24.5,31.4+x,24.5);
            if(size==16){
                rect(36,16,40,20,fire?"FFE65F":"FFEC05");
                rect(32,20,36,24,fire?"FFDD25":"FFEF04");
                rect(24,32,28,36,fire?"FF8F00":"FFEB09");
                rect(20,36,24,40,fire?"FF7304":"FFEB09");
            } else {
                rect(35.2,16,38.4,19.2,fire?"FFE65F":"FFEC05");
                rect(32,19.2,35.2,22.4,fire?"FFDD25":"FFEF04");
                rect(25.6,32,28.8,35.2,fire?"FF8F00":"FFEB09");
                rect(22.4,35.2,25.6,38.4,fire?"FF7304":"FFEB09");
            }
        }
    }
    internal void line(string stroke,double width,params double[] coords){
        var p=new GraphicsPath();var pts=new PointF[coords.Length/2];
        for(int i=0;i<pts.Length;i++)pts[i]=Pt(coords[2*i],coords[2*i+1]);
        p.AddLines(pts);shape(p,null,stroke,width,'V');
    }
    internal void curve(string d,string fill,string stroke=null,double width=0,char dir='V'){
        var p=new GraphicsPath();string[] a=d.Split(new char[]{',',' ','\n','\r'},StringSplitOptions.RemoveEmptyEntries);
        int i=0;Func<PointF> next=delegate(){return Pt(double.Parse(a[i++]),double.Parse(a[i++]));};
        PointF last=new PointF();
        while(i<a.Length){
            switch(a[i++]){
              case "M":last=next();p.StartFigure();break;
              case "L":p.AddLine(last,last=next());break;
              case "C":p.AddBezier(last,next(),next(),last=next());break;
              case "Z":p.CloseFigure();break;
              default:throw new FormatException(a[i-1]);
            }
        }
        shape(p,fill,stroke,width,dir);
    }
    // Open jaw faces north-west. Variants change the jaw, shoulder, handle and material.
    internal void wrench(string face,string stroke,string inset,string shine,bool ring,bool square,double width){
        at(0,0);
        string head=square?
          "M 3 12 L 10 19 L 16.8 17.1 L 18.7 10.1 L 11.6 3.2 L 19 2.8 L 25 8 L 26.1 16.4 ":
          "M 3.6 11.6 L 10.7 18.7 L 17 17 L 18.7 10.7 L 11.6 3.6 C 20.5 1.4 27.1 7.3 25.3 17.4 ";
        string handle=ring?
          "L 55.2 47.2 C 59.1 47.2 61.95 50.7 61.95 54.6 C 61.95 58.65 58.65 61.95 54.6 61.95 C 50.7 61.95 47.2 59.1 47.2 55.2 ":
          "L 59.5 51.6 L 51.6 59.5 ";
        string end=square?"L 16.4 26.1 L 8 25 L 2.8 19 Z":
          "L 17.4 25.3 C 7.3 27.1 1.4 20.5 3.6 11.6 Z";
        if(tiny){
            head="M 3 12.5 L 10 19.5 L 17.2 17.2 L 19.5 10 L 12.5 3 C 21 1.6 27 7.8 25.5 17.3 ";
            handle="L 59.4 51.2 L 51.2 59.4 ";
            end="L 17.3 25.5 C 7.8 27 1.6 21 3 12.5 Z";
        }
        curve(head+handle+end,face,stroke,weight(width,.75),'V');
        if(!tiny && ring)oval(52,52,5.2,5.2,stroke);
        if(!tiny && inset!=null)line(inset,small?1.9:2.55,24,24,47.5,47.5);
        if(fine && shine!=null) {
            line(shine,1,25.6,22.3,49.5,46.2);
            if(!square)curve("M 16.4 5 C 20.9 5.3 23.8 9.3 23.3 14.4",null,shine,.95);
            else line(shine,.95,16,4.7,18.5,4.7,23.2,8.6);
            line(shine,.95,5.2,16.3,10,21,18.4,18.5);
        }
    }

    // Integer box integration of premultiplied samples, with no background matte.
    byte[] frame(int n,bool cfg,string name){
        size=n;int factor=n<=64?16:n==128?8:6,m=n*factor;
        svg=new StringBuilder();defs=new StringBuilder();serial=0;at(0,0);
        byte[] raw=new byte[m*m*4],outp=new byte[n*n*4];int count=factor*factor;
        using(var b=new Bitmap(m,m,PixelFormat.Format32bppPArgb)){
            using(graphics=Graphics.FromImage(b)){
                graphics.SmoothingMode=SmoothingMode.None;
                graphics.PixelOffsetMode=PixelOffsetMode.Half;
                graphics.Clear(Color.Transparent);graphics.ScaleTransform(m/64f,m/64f);
                Draw(cfg);
            }
            var bits=b.LockBits(new Rectangle(0,0,m,m),ImageLockMode.ReadOnly,PixelFormat.Format32bppPArgb);
            Marshal.Copy(bits.Scan0,raw,0,raw.Length);b.UnlockBits(bits);
        }
        for(int y=0;y<n;y++)for(int x=0;x<n;x++){
            int aa=0,bb=0,gg=0,rr=0;
            for(int j=0;j<factor;j++){
                int k=4*((factor*y+j)*m+x*factor);
                for(int i=0;i<factor;i++){
                    bb+=raw[k++];gg+=raw[k++];rr+=raw[k++];aa+=raw[k++];
                }
            }
            int q=4*(y*n+x);int a=(aa+count/2)/count;
            if(a>0){
                outp[q]=(byte)((bb*255+aa/2)/aa);outp[q+1]=(byte)((gg*255+aa/2)/aa);
                outp[q+2]=(byte)((rr*255+aa/2)/aa);outp[q+3]=(byte)a;
            }
        }
        if(n==256){
            string vector="<svg xmlns=\""+ns+"\" width=\"256\" height=\"256\" viewBox=\"0 0 64 64\" stroke-linecap=\"round\" stroke-linejoin=\"round\">\n"+
                "<defs>\n"+defs+"</defs>\n"+svg+"</svg>\n";
            File.WriteAllText(name+".svg",vector.Replace("\r\n","\n"),new UTF8Encoding(false));
        }
        return outp;
    }
    static byte[] encode(byte[] bgra,int n){
        using(var ms=new MemoryStream()){
            if(n>=128)using(var b=new Bitmap(n,n,PixelFormat.Format32bppArgb)){
                var bits=b.LockBits(new Rectangle(0,0,n,n),ImageLockMode.WriteOnly,PixelFormat.Format32bppArgb);
                Marshal.Copy(bgra,0,bits.Scan0,bgra.Length);b.UnlockBits(bits);
                b.Save(ms,ImageFormat.Png);
            }else using(var w=new BinaryWriter(ms)){
                int stride=((n+31)/32)*4;
                w.Write(40);w.Write(n);w.Write(2*n);w.Write((ushort)1);w.Write((ushort)32);
                w.Write(0);w.Write(n*n*4);for(int i=0;i<4;i++)w.Write(0);
                for(int y=n-1;y>=0;y--)w.Write(bgra,y*n*4,n*4);
                for(int y=n-1;y>=0;y--){
                    byte[] mask=new byte[stride];
                    for(int x=0;x<n;x++)if(bgra[(y*n+x)*4+3]==0)mask[x/8]|=(byte)(128>>(x%8));
                    w.Write(mask);
                }
            }
            return ms.ToArray();
        }
    }
    void render(string dst,bool cfg){
        string name=Path.Combine(dst,cfg?"firettycfg":"firetty");
        var frames=new List<byte[]>();var pixels=new Dictionary<int,byte[]>();
        foreach(int n in sizes){
            byte[] raw=frame(n,cfg,name);frames.Add(encode(raw,n));pixels[n]=raw;
        }
        using(var w=new BinaryWriter(File.Create(name+".ico"))){
            w.Write((ushort)0);w.Write((ushort)1);w.Write((ushort)sizes.Length);
            int off=6+sizes.Length*16;
            for(int i=0;i<sizes.Length;i++){
                int n=sizes[i];
                w.Write((byte)(n%256));w.Write((byte)(n%256));w.Write((short)0);
                w.Write((ushort)1);w.Write((ushort)32);w.Write(frames[i].Length);w.Write(off);off+=frames[i].Length;
            }
            foreach(byte[] frame in frames)w.Write(frame);
        }
        Inspect(name+".ico",pixels);
    }
    public static void Main(string[] args){
        CultureInfo.CurrentCulture=CultureInfo.InvariantCulture;
        if(args.Length<1)throw new ArgumentException("Pass a new output directory");
        string d=Path.GetFullPath(args[0]);
        if(Directory.Exists(d))throw new IOException("Use a new folder for the generated files");
        Directory.CreateDirectory(d);
        foreach(Type t in typeof(Art).Assembly.GetTypes())if(t.BaseType==typeof(Art)){
            Art a=(Art)Activator.CreateInstance(t);
            string dir=Directory.CreateDirectory(Path.Combine(d,t.Name)).FullName;
            a.render(dir,false);a.render(dir,true);
        }
#if SHEET
        if(args.Length==2)Sheet.Draw(d,Path.GetFullPath(args[1]));
#endif
    }
}
