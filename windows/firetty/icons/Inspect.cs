// Read back every finished icon through USER32 and GDI. No input desktop, window or shell is modified.
using System;
using System.IO;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Collections.Generic;

abstract partial class Art {
    [StructLayout(LayoutKind.Sequential)] struct IconInfo {
        public int icon,hotX,hotY;
        public IntPtr mask,colour;
    }
    [StructLayout(LayoutKind.Sequential)] struct GdiInfo {
        public int type,w,h,stride;
        public ushort planes,bits;
        public IntPtr pixels;
    }
    [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern IntPtr LoadImageW(IntPtr instance,string path,uint type,int w,int h,uint flags);
    [DllImport("user32.dll")] static extern bool DrawIconEx(IntPtr dc,int x,int y,IntPtr h,int w,int ht,uint step,IntPtr brush,uint flags);
    [DllImport("user32.dll")] static extern bool GetIconInfo(IntPtr icon,out IconInfo info);
    [DllImport("user32.dll")] static extern bool DestroyIcon(IntPtr h);
    [DllImport("gdi32.dll")] static extern int GetObjectW(IntPtr h,int len,out GdiInfo info);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr h);
    static void Check(bool valid,string msg){if(!valid)throw new InvalidDataException(msg);}
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc,IntPtr h);
    [DllImport("gdi32.dll")] static extern IntPtr CreateDIBSection(IntPtr dc,int[] bmi,int mode,out IntPtr bits,IntPtr section,int offset);
    [DllImport("gdi32.dll")] static extern bool GdiFlush();
    internal static Bitmap Decode(string file,int w,int h,Color bg){
        IntPtr icon=LoadImageW(IntPtr.Zero,file,1,w,h,0x10); // IMAGE_ICON, LR_LOADFROMFILE
        Check(icon!=IntPtr.Zero,"LoadImage "+file+" "+w+" error "+Marshal.GetLastWin32Error());
        try {
            IconInfo ii;Check(GetIconInfo(icon,out ii),"GetIconInfo");
            try {
                GdiInfo gi;int bytes=Marshal.SizeOf(typeof(GdiInfo));
                Check(GetObjectW(ii.colour,bytes,out gi)>0 && gi.w==w && gi.h==h,"XOR dimensions");
                Check(GetObjectW(ii.mask,bytes,out gi)>0 && gi.w==w && gi.h==h && gi.bits==1,"AND dimensions");
            } finally {DeleteObject(ii.mask);DeleteObject(ii.colour);}
            IntPtr dc=CreateCompatibleDC(IntPtr.Zero),bits;
            int[] header={40,w,-h,0x00200001,0,4*w*h,0,0,0,0};
            IntPtr dib=CreateDIBSection(dc,header,0,out bits,IntPtr.Zero,0);
            Check(dib!=IntPtr.Zero,"DIB Section");
            IntPtr old=SelectObject(dc,dib);
            try {
                int[] raw=new int[w*h];
                for(int i=0;i<raw.Length;i++)raw[i]=bg.ToArgb();
                Marshal.Copy(raw,0,bits,raw.Length);
                Check(DrawIconEx(dc,0,0,icon,w,h,0,IntPtr.Zero,3),"DrawIconEx");
                GdiFlush();Marshal.Copy(bits,raw,0,raw.Length);
                var b=new Bitmap(w,h,PixelFormat.Format32bppRgb);
                var data=b.LockBits(new Rectangle(0,0,w,h),ImageLockMode.WriteOnly,PixelFormat.Format32bppRgb);
                Marshal.Copy(raw,0,data.Scan0,raw.Length);b.UnlockBits(data);
                return b;
            } finally {SelectObject(dc,old);DeleteObject(dib);DeleteDC(dc);}
        } finally {DestroyIcon(icon);}
    }
    static void Inspect(string file,Dictionary<int,byte[]> pixels){
        byte[] all=File.ReadAllBytes(file);
        int maxError=0;
        using(var rd=new BinaryReader(new MemoryStream(all))){
            Check(rd.ReadInt32()==65536&&rd.ReadUInt16()==sizes.Length,"ICONDIR");
            int end=6+sizes.Length*16;
            for(int i=0;i<sizes.Length;i++){
                int n=sizes[i];byte[] refdata=pixels[n];
                rd.BaseStream.Position=6+i*16;
                Check(rd.ReadByte()==n%256 && rd.ReadByte()==n%256 && rd.ReadInt16()==0 &&
                      rd.ReadUInt16()==1 && rd.ReadUInt16()==32,"ICONDIRENTRY");
                int len=rd.ReadInt32(),pos=rd.ReadInt32();
                Check(pos==end && len>0 && len<=all.Length-pos,"frame range");
                end=pos+len;rd.BaseStream.Position=pos;
                int stride=((n+31)/32)*4;
                if(n<128)Check(len==40+4*n*n+n*stride&&rd.ReadInt32()==40&&rd.ReadInt32()==n&&rd.ReadInt32()==2*n&&
                    rd.ReadUInt16()==1&&rd.ReadUInt16()==32&&rd.ReadInt32()==0,"DIB");
                else {
                    Check(rd.ReadUInt32()==0x474e5089,"PNG");
                    using(var s=new MemoryStream(all,pos,len))
                    using(var b=new Bitmap(s)){
                        Check(b.Width==n&&b.Height==n,"PNG dimensions");
                        for(int y=0;y<n;y++)for(int x=0;x<n;x++)
                            Check(BitConverter.ToInt32(refdata,4*(n*y+x))==b.GetPixel(x,y).ToArgb(),"PNG pixel");
                    }
                }
                int transparent=0,partial=0,solid=0,maxBorder=0;
                foreach(int value in new[]{18,252}){
                    Color bg=Color.FromArgb(value,value,value);
                    using(var b=Decode(file,n,n,bg)){
                        for(int y=0;y<n;y++)for(int x=0;x<n;x++){
                            int q=4*(y*n+x),a=refdata[q+3];
                            if(n<128){
                                int dest=pos+40+4*((n-y-1)*n+x);
                                Check(BitConverter.ToInt32(all,dest)==BitConverter.ToInt32(refdata,q),"DIB pixel");
                                bool andBit=(all[pos+40+4*n*n+(n-y-1)*stride+x/8]&(128>>(x%8)))!=0;
                                Check(andBit==(a==0),"mask");
                            }
                            if(a==0)transparent++;else if(a==255)solid++;else partial++;
                            if(x==0||y==0||x+1==n||y+1==n)maxBorder=Math.Max(maxBorder,a);
                            int actual=b.GetPixel(x,y).ToArgb();
                            for(int k=0;k<3;k++){
                                int expected=(refdata[q+k]*a+value*(255-a)+127)/255;
                                maxError=Math.Max(maxError,Math.Abs(expected-((actual>>(8*k))&255)));
                            }
                        }
                    }
                }
                Check(transparent>0&&partial>0&&solid>0,"alpha");
                Check(maxBorder<255,"outside row covered at "+n);
                if(maxError>2)throw new Exception("Windows composite differs at "+n+", max channel delta "+maxError);
            }
            Check(end==all.Length,"trailing data");
        }
        Console.WriteLine("{0}/{1}: frames=9, Windows colour/mask/alpha OK, max delta={2}",
            Path.GetFileName(Path.GetDirectoryName(file)),Path.GetFileName(file),maxError);
    }
}
