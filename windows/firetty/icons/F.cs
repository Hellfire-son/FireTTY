// F. Chamfered graphite case, cold blue display and amber plasma.
class F : Art {
    const string shade="101930";
    void computer(double x,double y){
        at(x,y);
        if(!tiny) {
            polygon("F6FDFF-C1CEDF-697996",shade,edge,0,22.5,4,19.4,34.5,19.4,34.5,25,31.2,28,0,28);
            polygon("3D4D71",null,0,31,22.8,33.7,20.8,33.7,24.6,31,26.85);
            rect(16.2,24,28.6,25.85,"16243B");
            rect(2.8,24,7.2,25.8,"91F9FF");
        } else box(.5,20.1,33,7.5,1.1,"ECFFFF-8E9FC5",shade,edge);
        polygon("BCDFFF-516B8A",shade,edge,3.1,4,7,.3,31,.3,31,17.6,27,21.9,3.1,21.9);
        polygon("CFECFF-748BAC",null,0,4.7,4.2,7.4,1.1,29.3,1.1,26.6,4.2);
        box(3,3.3,24.8,18.9,1.35,"A0B7D0-506183",shade,edge);
        if(!tiny)box(4,4.3,22.7,16.9,.6,null,"C1D8EE",.87);
        if(tiny)box(5.7,5,19.45,14.4,.65,"51CCFF-1870FC-2613C5",null,0,'D');
        else box(5.7,5.65,19.45,13.6,.65,"009FFF-2248FD-1911A5",shade,.82,'D');
        if(!tiny) {
            curve("M 6.4 18.5 C 13.2 17.8 18.2 16.3 24.5 8.3 L 24.5 18.5 Z","3DD9FF-0E32DD",null,0,'D');
            if(fine)line("87FAFF",.65,6.77,10.24,6.77,6.75,11.42,6.75);
        }
    }
    internal override void Draw(bool configuration){
        computer(27,2);computer(2,33.8);at(0,0);
        flash("FFEC60-FFB10C-FF6504-FF3900",shade,weight(2.65,1.08),45.9,10.3,15.7,33.5,29.1,31.3,14.9,47.7,47.4,22.2,33.6,24.5);
        if(!tiny)polygon("FFFF8A-FFBE19-FF6500",null,0,44.6,11.8,17.35,32.55,35.6,28.2,17.7,44.98,42.5,24.7,30.6,25.9);
        if(fine)line("FFFFFF",.76,25,28.9,31.6,23.6);
        if(configuration)wrench("F6FDFF-CEDFF3-8ABDDE-DBF0FF",shade,"36517A","FFFFFF",true,true,1.73);
    }
}
