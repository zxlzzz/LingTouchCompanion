package com.lingtouch.companion;
import java.nio.*;
import java.nio.file.*;
import java.util.*;

/** Runs the production Android preprocessing/decoder without Android APIs. */
public final class FindReplay {
    static void floats(Path path,float[] values)throws Exception {
        ByteBuffer b=ByteBuffer.allocate(values.length*4).order(ByteOrder.LITTLE_ENDIAN);b.asFloatBuffer().put(values);Files.write(path,b.array());
    }
    public static void main(String[] args)throws Exception {
        Path dir=Path.of(args[1]);int category=args.length>2?Integer.parseInt(args[2]):41;
        FindConfig config=new FindConfig(Files.readString(Path.of(args[3])));
        List<Path> files=new ArrayList<>();try(var stream=Files.list(dir)){stream.filter(p->p.toString().endsWith(".rgba")).sorted().forEach(files::add);}
        StringJoiner json=new StringJoiner(",","[","]");
        for(Path file:files){String stem=file.getFileName().toString().replace(".rgba","");byte[] rgba=Files.readAllBytes(file);
            if(args[0].equals("prepare")) {
                int[] pixels=new int[640*480];for(int i=0;i<pixels.length;i++) pixels[i]=0xff000000|((rgba[4*i]&255)<<16)|((rgba[4*i+1]&255)<<8)|(rgba[4*i+2]&255);
                if(!Arrays.equals(rgba,FindDetection.rgba(pixels)))throw new AssertionError("RGBA conversion");
                floats(dir.resolve(stem+".input.f32"),FindDetection.rgbToNchw(pixels));
            } else {
                byte[] bytes=Files.readAllBytes(dir.resolve(stem+".output.f32"));float[] raw=new float[84*6300];ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer().get(raw);
                List<FindDetection> boxes=FindDetection.decode(raw,category,config.value("SCORE",category));
                float max=0;for(int i=0;i<6300;i++) max=Math.max(max,raw[(4+category)*6300+i]);
                StringJoiner bs=new StringJoiner(",","[","]");for(FindDetection b:boxes) bs.add("["+b.x0+","+b.y0+","+b.x1+","+b.y1+","+b.score+"]");
                json.add("{\"image\":\""+stem+".jpg\",\"max_score\":"+max+",\"boxes\":"+bs+"}");
            }
        }
        if(!args[0].equals("prepare")) Files.writeString(dir.resolve("detections.json"),json.toString());
        System.out.println(args[0]+": "+files.size()+" frames using production FindDetection");
    }
}
