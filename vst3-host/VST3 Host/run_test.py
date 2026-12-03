import subprocess,sys,os
V="/Library/Audio/Plug-Ins/VST3/"
for n in sys.argv[1:]:
    try:
        r=subprocess.run(["./VST3 Host.app/Contents/MacOS/VST3Host","--test",V+n+".vst3"],capture_output=True,text=True,timeout=40)
        print(n,"->",r.returncode,*[l for l in r.stdout.splitlines() if "|" in l or "FAIL" in l],sep="\n  ",flush=True)
    except subprocess.TimeoutExpired: print(n,"-> TIMEOUT",flush=True)
