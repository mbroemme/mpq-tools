from pathlib import Path
from tempfile import TemporaryDirectory
import hashlib,sys,stat,subprocess,os,json
if not __debug__: raise RuntimeError("Assertions required")
os.umask(0o022)
exe=Path(sys.argv[1]).resolve()
fixtures=Path('fixtures').resolve()
def inv(d):
 def entry(p):
  s=p.lstat()
  content=os.readlink(p) if p.is_symlink() else None if p.is_dir() else hashlib.sha256(p.read_bytes()).hexdigest()
  return [s.st_ino,oct(s.st_mode),content]
 return {str(p.relative_to(d)):entry(p) for p in d.rglob('*')}
def trial(key,args,rc,files,notice=None):
 with TemporaryDirectory(dir='.') as tmp:
  d=Path(tmp).resolve()
  (d/'out').mkdir()
  (d/'safe').write_bytes(b'untouched')
  (d/'redirect').symlink_to('out')
  if key=='generated':(d/'file000001.bin').write_bytes(b'old')
  if key in ['occupied','partial']:(d/'out/one').write_bytes(b'prior')
  if key=='child':(d/'out/dir').symlink_to('..')
  if key=='leaf':(d/'out/one').symlink_to('../safe')
  if key=='decode':
   a=bytearray((fixtures/'matrix1').read_bytes());a[49665+69]=0;(d/'bad').write_bytes(a)
  before=inv(d)
  p=subprocess.run([exe,*args],cwd=d,capture_output=True)
  after=inv(d)
  print(json.dumps([key,str(exe),list(map(str,args)),p.returncode,p.stdout.decode(),p.stderr.decode(),before,after]),flush=True)
  assert p.returncode==rc,(key,p.stderr)
  if notice is not None:
   assert p.stdout==''.join('Extracted: '+n+'\n' for n in notice).encode()
   assert bool(p.stderr)==bool(rc)
   if rc:
    op={'occupied':'publish','partial':'publish','leaf':'publish','decode':'cannot read member','child':'open directory','missing':'open directory','redirect/.':'open directory'}
    assert op[key] in p.stderr.decode(),(key,p.stderr)
  allowed=set(before)
  for n,b in files.items():
   f=d/n
   assert f.read_bytes()==b and stat.S_IMODE(f.stat().st_mode)==0o600,n
   while f!=d:
    if f.is_dir() and str(f.relative_to(d)) not in before:assert stat.S_IMODE(f.stat().st_mode)==0o700
    allowed.add(str(f.relative_to(d)));f=f.parent
  assert set(after)==allowed
  for n,v in before.items():
   if n not in files:assert after[n]==v
results=[]
def check(key,*args):
 try:
  trial(key,*args)
 except Exception:
  import traceback
  traceback.print_exc()
  print('FAIL',key)
  results.append(False)
 else:
  print('PASS',key)
  results.append(True)

if sys.argv[2]=='cli':
 r=['extract','--preserve-paths','-C','out']
 m=fixtures/'matrix1'
 check('generated',['extract','-i','1',m],0,{'file000001.bin':b'\1'},['file000001.bin'])
 check('nested',r+['-i','0','-i','5',m],0,{'out/zero':b'','out/dir/secret.bin':bytes(i%57+5 for i in range(1048583))},['zero','dir/secret.bin'])
 check('shared',r+['-n','data/items','-n','data/other',fixtures/'mixed'],0,{'out/data/items':b'C','out/data/other':b'D'},['data/items','data/other'])
 for k,i in [('occupied',1),('child',5),('leaf',1)]:check(k,r+['-i',str(i),m],1,{},[])
 check('partial',r+['-i','0','-i','1',m],1,{'out/zero':b''},['zero'])
 for n in ['missing','redirect/.']:check(n,r[:-1]+[n,fixtures/'empty'],1,{},[])
 check('decode',r+['-i','2','bad'],1,{},[])
print(f'{sum(results)}/10 CLI cases passed')
if len(results)!=10 or not all(results): sys.exit(1)
