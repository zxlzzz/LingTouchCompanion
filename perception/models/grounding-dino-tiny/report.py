from statistics import median
rows=[x.split() for x in open('offline.log') if x.split() and x.split()[0] in ['640','native','single']]
for mode in ['640','native','single']:
 a=[r for r in rows if r[0]==mode]
 if not a:continue
 def pos(r):return r[2]==['key','key','glasses','glasses','power_strip'][int(r[1])]
 print(mode,len(a),'median ms',median(int(r[8]) for r in a),'peak',max(int(r[9]) for r in a)/1024)
 for r in a:
  if pos(r) or float(r[3])>=30:print(*r[1:8])
 print('neg max',max(float(r[3]) for r in a if not pos(r)))
