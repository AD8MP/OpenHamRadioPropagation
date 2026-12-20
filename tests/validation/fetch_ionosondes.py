#!/usr/bin/env python3
"""Fetch the inputs for skywave_vs_ionosondes.cpp.

Downloads 30 days of ionosonde readings from prop.kc2g.com (data from GIRO and
other ionosonde networks) and the daily 10.7 cm solar flux from NOAA SWPC, then
writes obs.csv (one reading per station per UT hour, within 15 minutes of the
hour, autoscaling confidence >= 25) and flux.csv (daily noon flux).
Run in an empty folder: python3 fetch_ionosondes.py
"""
import json, datetime as dt, calendar, urllib.request
def get(url):
    with urllib.request.urlopen(url, timeout=300) as r: return json.load(r)
d=get('https://prop.kc2g.com/api/history.json?days=30')
out=open('obs.csv','w'); out.write('code,lat,lon,t,cs,fof2,mufd,hmf2\n')
n=0
for s in d:
    if not s['history']: continue
    lat=float(s['latitude']); lon=float(s['longitude']); lon=lon-360 if lon>180 else lon
    best={}
    for t,cs,f,m,h in s['history']:
        T=calendar.timegm(dt.datetime.strptime(t,'%Y-%m-%d %H:%M:%S').timetuple())
        hr=round(T/3600); off=abs(T-hr*3600)
        if off>900 or cs is None or cs<25 or not f: continue
        if hr not in best or off<best[hr][0]: best[hr]=(off,cs,f,m,h)
    for hr,(off,cs,f,m,h) in sorted(best.items()):
        out.write(f"{s['code']},{lat},{lon},{hr*3600},{cs},{f},{m or 0},{h or 0}\n"); n+=1
print(n,'hourly obs')
e=get('https://services.swpc.noaa.gov/json/f107_cm_flux.json')
fl=sorted((calendar.timegm(dt.datetime.strptime(r['time_tag'],'%Y-%m-%dT%H:%M:%S').timetuple()),r['flux']) for r in e if r['reporting_schedule']=='Noon')
open('flux.csv','w').write('t,flux\n'+''.join(f'{a},{b}\n' for a,b in fl))
