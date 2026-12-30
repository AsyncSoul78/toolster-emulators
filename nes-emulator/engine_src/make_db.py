# База игр в виде массива: python make_db.py <NstDatabase.xml> -> db.cpp
import sys
d = open(sys.argv[1], 'rb').read()
open('db.cpp', 'w').write('extern const unsigned char nst_db[]; extern const unsigned nst_db_size;\nconst unsigned nst_db_size=%d;\nconst unsigned char nst_db[]={%s};\n' % (len(d), ','.join(map(str, d))))
