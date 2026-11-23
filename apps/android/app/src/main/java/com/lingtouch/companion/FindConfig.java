package com.lingtouch.companion;
import java.util.HashMap;
import java.util.Map;

/** Values always come from nativeConfigText (canonical core config), including class overrides. */
public final class FindConfig {
    private final Map<String,String> values=new HashMap<>();
    public FindConfig(String text) {
        for(String line:text.split("\n")) {line=line.split("#",2)[0].trim(); int at=line.indexOf('=');
            if(at>0) values.put(line.substring(0,at).trim(),line.substring(at+1).trim());
        }
    }
    public double value(String name,int category) {
        String prefix="FIND_";
        if("true".equals(values.get("FIND_USE_CLASS_OVERRIDES"))) {
            if(category==39) prefix="FIND_BOTTLE_"; else if(category==41) prefix="FIND_CUP_";
        }
        String v=values.get(prefix+name);
        if(v==null) throw new IllegalStateException("Missing finding setting: "+prefix+name);
        return Double.parseDouble(v);
    }
}
