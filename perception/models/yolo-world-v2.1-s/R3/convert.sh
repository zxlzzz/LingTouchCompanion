set -ex
"$L/tools/converter/converter/converter_lite" --fmk=ONNX --modelFile=$1.onnx --outputFile=$1 --inputDataFormat=NCHW --outputDataFormat=NCHW "${@:2}"
"$L/tools/benchmark/benchmark" --modelFile=$1.ms --loopCount=1 --warmUpLoopCount=0
