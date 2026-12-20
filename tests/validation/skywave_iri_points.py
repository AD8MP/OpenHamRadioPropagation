import numpy as np, PyIRI, PyIRI.main_library as ml, csv
lats=np.arange(-60,61,10.0); lons=np.arange(-180,180,30.0)
LA,LO=np.meshgrid(lats,lons); alat=LA.ravel(); alon=LO.ravel()
UT=np.arange(0,24,2.0)
rows=[]
for F in (70,150):
  for mth in (3,6,9,12):
    F2,F1,E,Es,sun,mag,EDP=ml.IRI_density_1day(2024,mth,15,UT,alon,alat,np.array([300.0]),F,PyIRI.coeff_dir,1)
    for it,ut in enumerate(UT):
      for ig in range(len(alat)):
        rows.append([F,2024,mth,15,ut,alat[ig],alon[ig],F2['fo'][it,ig],E['fo'][it,ig],F2['hm'][it,ig]])
with open('iri.csv','w',newline='') as f:
  w=csv.writer(f); w.writerow(['F107','y','m','d','ut','lat','lon','foF2','foE','hmF2']); w.writerows(rows)
print(len(rows))
