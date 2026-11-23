package com.lingtouch.companion;
import ai.onnxruntime.OnnxTensor;
import ai.onnxruntime.OrtEnvironment;
import ai.onnxruntime.OrtException;
import ai.onnxruntime.OrtSession;
import java.nio.FloatBuffer;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/** CPU model runner shared verbatim by the APK and desktop Java ORT replay. */
public final class FindModel implements AutoCloseable {
    public static final class Prediction {
        public final byte[] rgba; public final List<FindDetection> boxes; public final float maxScore;
        Prediction(byte[] rgba,List<FindDetection> boxes,float maxScore) {this.rgba=rgba;this.boxes=boxes;this.maxScore=maxScore;}
    }
    private final OrtEnvironment env=OrtEnvironment.getEnvironment();
    private final OrtSession.SessionOptions options=new OrtSession.SessionOptions();
    private final OrtSession session; private final String input;
    public FindModel(byte[] bytes)throws OrtException {
        options.setIntraOpNumThreads(4);options.setInterOpNumThreads(1);
        options.setExecutionMode(OrtSession.SessionOptions.ExecutionMode.SEQUENTIAL);
        options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT);
        session=env.createSession(bytes,options);input=session.getInputNames().iterator().next();
    }
    public Prediction run(int[] argb,int category,double threshold)throws OrtException {
        try(OnnxTensor tensor=OnnxTensor.createTensor(env,FloatBuffer.wrap(FindDetection.rgbToNchw(argb)),new long[]{1,3,480,640});
            OrtSession.Result result=session.run(Collections.singletonMap(input,tensor))) {
            OnnxTensor output=(OnnxTensor)result.get(0);
            if(!Arrays.equals(output.getInfo().getShape(),new long[]{1,84,6300})) throw new IllegalStateException("识别模型输出尺寸不符");
            float[] raw=new float[84*6300];output.getFloatBuffer().get(raw);float max=0;
            for(int i=0;i<6300;i++) max=Math.max(max,raw[(4+category)*6300+i]);
            return new Prediction(FindDetection.rgba(argb),FindDetection.decode(raw,category,threshold),max);
        }
    }
    @Override public void close()throws OrtException {session.close();options.close();}
}
