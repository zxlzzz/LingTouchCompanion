import onnx as o,numpy as np
from onnx import helper as h,numpy_helper as nh
m=o.load('yolov8s-worldv2.onnx')
g=m.graph
nodes=[]
for n in g.node:
 if n.name.endswith('/dfl/conv/Conv'):
  w=nh.to_array(next(i for i in g.initializer if i.name==n.input[1]))
  assert w.shape==(1,16,1,1) and len(n.input)==2
  g.initializer.extend([nh.from_array(w,'bins'),nh.from_array(np.array([1],np.int64),'axis1')])
  nodes.extend([h.make_node('Mul',[n.input[0],'bins'],['weighted'],name='weighted'),h.make_node('ReduceSum',['weighted','axis1'],n.output,name='expectation',keepdims=1)])
 elif n.op_type=='Clip':
  assert n.input[1] and not any(n.input[2:])
  nodes.append(h.make_node('Max',n.input[:2],n.output,name='norm_floor'))
 else:nodes.append(n)
del g.node[:]
g.node.extend(nodes)
g.initializer.remove(next(i for i in g.initializer if i.name=='model.22.dfl.conv.weight'))
o.checker.check_model(m)
o.save(m,'world14.onnx')
