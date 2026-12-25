import statistics
for s in ('v8s','11s','11m'):
 a=[l.split() for l in open('ye3.log') if l.startswith(s+' ')]
 if not a: continue
 print(s,statistics.median(float(x[9]) for x in a))
 for j in '01234':
  r=[x for x in a if x[1]==j]
  pos=[x for x in r if x[3]=='00779'[int(x[2])]]
  neg=[float(x[4]) for x in r if x not in pos]
  if neg:print(j,*[x[4] for x in pos], 'neg',max(neg))
