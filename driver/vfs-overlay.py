import os,sys,json
out=sys.argv.pop(1); roots=[]
for d in sys.argv[1:]:
    ents=[]
    for r,_,fs in os.walk(d):
        ents.append({"type":"directory","name":r,"contents":[{"type":"file","name":f,"external-contents":os.path.join(r,f)} for f in fs]})
    roots+=ents
json.dump({"version":0,"case-sensitive":"false","roots":roots},open(out,'w'))
