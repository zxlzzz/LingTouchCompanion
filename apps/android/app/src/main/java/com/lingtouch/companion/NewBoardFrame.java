package com.lingtouch.companion;

/** Exact direction-A PCB1_2 mapping from Harmony NewBoardFrame.ets. */
public final class NewBoardFrame {
    public static final int MAX_DOTS=20;
    private static final int[] POS=new int[54], BIT=new int[54], SIG=new int[6];
    private static final int[] COL_ORDER={4,3,5,2,6,1,7,0,8};
    static {
        int[][] layout={{2,5,8},{1,4,7},{0,3,6}}, map={{2,1},{1,1},{0,1},{2,0},{1,0},{0,0}};
        for(int mr=0;mr<3;mr++) for(int mc=0;mc<3;mc++) for(int bit=0;bit<6;bit++) {
            int row=mc*2+map[bit][1], col=8-(mr*3+map[bit][0]);
            POS[row*9+col]=layout[mr][mc]; BIT[row*9+col]=bit;
        }
        for(int bit=0;bit<6;bit++) SIG[(1-map[bit][1])*3+map[bit][0]]=bit;
    }
    public static byte[] encode(String cells, boolean unknownRaised, boolean signalsEnabled) {
        if(cells.length()!=54) throw new IllegalArgumentException("Expected 54 cells");
        byte[] out=new byte[10]; boolean[] up=new boolean[54],sig=new boolean[6]; int kept=0;
        for(int i=0;i<54;i++) {char ch=cells.charAt(i);up[i]=ch=='1'||(unknownRaised&&ch!='0');
            if(up[i]) sig[(i/9<3?0:1)*3+(i%9)/3]=true;
        }
        for(int i=0;i<6;i++) if(signalsEnabled&&sig[i]) {out[9]|=1<<SIG[i];kept++;}
        for(int r=5;r>=0;r--) for(int c:COL_ORDER) {int i=r*9+c;
            if(up[i]&&kept<MAX_DOTS) {out[POS[i]]|=1<<BIT[i];kept++;}
        }
        return out;
    }
    private NewBoardFrame() {}
}
