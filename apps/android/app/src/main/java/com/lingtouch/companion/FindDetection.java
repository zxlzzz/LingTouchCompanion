package com.lingtouch.companion;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

/** Shared by Android and desktop replay; requested-class-only v8s postprocessing. */
public final class FindDetection {
    public final double x0,y0,x1,y1,score;
    public FindDetection(double x0,double y0,double x1,double y1,double score) {
        this.x0=x0;this.y0=y0;this.x1=x1;this.y1=y1;this.score=score;
    }
    public static double overlap(FindDetection a,FindDetection b) {
        double s=Math.max(0,Math.min(a.x1,b.x1)-Math.max(a.x0,b.x0))*Math.max(0,Math.min(a.y1,b.y1)-Math.max(a.y0,b.y0));
        return s/Math.max(1,(a.x1-a.x0)*(a.y1-a.y0)+(b.x1-b.x0)*(b.y1-b.y0)-s);
    }
    public static float[] rgbToNchw(int[] argb) {
        if(argb.length!=640*480) throw new IllegalArgumentException("Expected VGA RGB");
        int n=argb.length;float[] out=new float[n*3];
        for(int i=0;i<n;i++) {int v=argb[i];out[i]=((v>>>16)&255)/255f;out[n+i]=((v>>>8)&255)/255f;out[2*n+i]=(v&255)/255f;}
        return out;
    }
    public static byte[] rgba(int[] argb) {
        byte[] out=new byte[argb.length*4];
        for(int i=0;i<argb.length;i++){int v=argb[i];out[4*i]=(byte)(v>>>16);out[4*i+1]=(byte)(v>>>8);out[4*i+2]=(byte)v;out[4*i+3]=(byte)255;}
        return out;
    }
    public static List<FindDetection> decode(float[] raw,int category,double threshold) {
        if(raw.length!=84*6300) throw new IllegalArgumentException("Expected [1,84,6300]");
        List<FindDetection> candidates=new ArrayList<>(),out=new ArrayList<>();
        for(int i=0;i<6300;i++) {
            double score=raw[(4+category)*6300+i]; if(score<threshold) continue;
            // Do the coordinate arithmetic as float, matching the deployed float32 tensor.
            float x=raw[i],y=raw[6300+i],w=raw[2*6300+i],h=raw[3*6300+i];
            FindDetection b=new FindDetection(Math.max(0,x-w/2),Math.max(0,y-h/2),Math.min(639,x+w/2),Math.min(479,y+h/2),score);
            if(b.x1-b.x0>=3&&b.y1-b.y0>=3) candidates.add(b);
        }
        candidates.sort(Comparator.comparingDouble((FindDetection b)->b.score).reversed());
        for(FindDetection b:candidates) {
            boolean suppressed=false;for(FindDetection a:out) if(overlap(a,b)>.45) {suppressed=true;break;}
            if(!suppressed) out.add(b); if(out.size()>=10) break;
        }
        return out;
    }
}
