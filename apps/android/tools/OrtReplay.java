package com.lingtouch.companion;
import java.nio.file.*;
import java.util.*;
/** Exact APK FindModel runner with desktop onnxruntime 1.20.0, after dependencies are available. */
public final class OrtReplay {
    public static void main(String[] args)throws Exception {
        Path dir=Path.of(args[0]);int category=Integer.parseInt(args[2]);FindConfig config=new FindConfig(Files.readString(Path.of(args[3])));
        List<Path> files=new ArrayList<>();try(var paths=Files.list(dir)){paths.filter(f->f.toString().endsWith(".rgba")).sorted().forEach(files::add);}
        StringJoiner rows=new StringJoiner(",","[","]");List<Double> timings=new ArrayList<>();
        try(FindModel model=new FindModel(Files.readAllBytes(Path.of(args[1])))) {
            for(Path f:files) {
                byte[] rgba=Files.readAllBytes(f);int[] pixels=new int[640*480];
                for(int i=0;i<pixels.length;i++) pixels[i]=0xff000000|((rgba[4*i]&255)<<16)|((rgba[4*i+1]&255)<<8)|(rgba[4*i+2]&255);
                long started=System.nanoTime();FindModel.Prediction p=model.run(pixels,category,config.value("SCORE",category));timings.add((System.nanoTime()-started)/1e6);
                StringJoiner bs=new StringJoiner(",","[","]");for(FindDetection b:p.boxes)bs.add("["+b.x0+","+b.y0+","+b.x1+","+b.y1+","+b.score+"]");
                rows.add("{\"image\":\""+f.getFileName().toString().replace(".rgba",".jpg")+"\",\"max_score\":"+p.maxScore+",\"boxes\":"+bs+"}");
            }
        }
        Files.writeString(dir.resolve("detections.json"),rows.toString());
        Files.writeString(dir.resolve("runtime.json"),"{\"runtime\":\"1.20.0\",\"provider\":[\"CPUExecutionProvider\"],\"threads\":4,\"path\":\"production FindModel.java\",\"times_ms\":"+timings+"}");
    }
}
