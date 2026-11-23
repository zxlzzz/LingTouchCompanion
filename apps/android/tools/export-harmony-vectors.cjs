const fs=require('fs'),path=require('path'),vm=require('vm');
const ts=require(process.env.FIND_TYPESCRIPT||'D:/commandline-tools-windows-x64-26.0.0.851/command-line-tools/hvigor/hvigor/node_modules/typescript');
const file=path.resolve(__dirname,'../../harmony/entry/src/main/ets/device/NewBoardFrame.ets');
const moduleObject={exports:{}};
vm.runInNewContext(ts.transpileModule(fs.readFileSync(file,'utf8'),{compilerOptions:{module:ts.ModuleKind.CommonJS}}).outputText,{exports:moduleObject.exports,module:moduleObject,Uint8Array});
const encode=moduleObject.exports.encodeNewBoard;let lines=[];
for(let i=0;i<54;i++){const cells='0'.repeat(i)+'1'+'0'.repeat(53-i);for(const sig of [false,true])lines.push([cells,0,+sig,Buffer.from(encode(cells,false,sig).bytes).toString('hex')].join('\t'));}
let seed=7331;for(let n=0;n<200;n++){let cells='';for(let i=0;i<54;i++){seed=(Math.imul(seed,1664525)+1013904223)>>>0;cells+='012'[seed%3];}for(const unknown of [false,true])for(const sig of [false,true])lines.push([cells,+unknown,+sig,Buffer.from(encode(cells,unknown,sig).bytes).toString('hex')].join('\t'));}
fs.writeFileSync(process.argv[2],lines.join('\n'));console.log('Harmony encoding vectors: '+lines.length);
