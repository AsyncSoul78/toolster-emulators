# Убирает из исходников всё, что принадлежит Nintendo: ключи, клиентский сертификат с ключом, цепочку сертификатов.
# Запуск: python strip_nintendo.py <папка azahar>. Повторный запуск безопасен.
import re, sys
from pathlib import Path

root = Path(sys.argv[1])
core = root / 'src/core'


def sub(path, pairs):
    text = path.read_text(encoding='utf-8')
    for old, new in pairs:
        if old in text:
            text = text.replace(old, new)
        elif new and new in text:
            continue
        else:
            raise SystemExit(f'не найдено в {path}: {old[:70]!r}')
    path.write_text(text, encoding='utf-8', newline='\n')


for rel in ('hw/default_keys.h', 'hle/service/http/ctr-common-1-key.h', 'hle/service/http/ctr-common-1-cert.h'):
    (core / rel).unlink(missing_ok=True)

sub(root / 'CMakeLists.txt', [
    ('option(ENABLE_BUILTIN_KEYBLOB "Enable the inclusion of the default crypto keys blob" ON)',
     'set(ENABLE_BUILTIN_KEYBLOB OFF) # no console keys in this build')])

http = core / 'hle/service/http/http_c.cpp'
if 'ctr_common_1_key_bin' in http.read_text(encoding='utf-8'):
    sub(http, [
        ('#include "ctr-common-1-cert.h"\n', ''), ('#include "ctr-common-1-key.h"\n', ''),
        ('''        LOG_ERROR(Service_HTTP, "ClCertA file missing, using default");

        cert_file_data.resize(ctr_common_1_cert_bin_size);
        memcpy(cert_file_data.data(), ctr_common_1_cert_bin, cert_file_data.size());

        key_file_data.resize(ctr_common_1_key_bin_size);
        memcpy(key_file_data.data(), ctr_common_1_key_bin, key_file_data.size());
''', '''        // No console certificates are shipped with this build.
        LOG_ERROR(Service_HTTP, "ClCertA file missing");
        return;
''')])

trust = core / 'hle/service/am/trust_chain.cpp'
text = trust.read_text(encoding='utf-8')
text, n = re.subn(r'// Retail \(public\) certificates that certs\.db.*?(?=// Walk limit for certificates)', '', text, flags=re.S)
text, k = re.subn(r'void EnsureDefaultCertificates\(\) \{.*?\n\}\n', '// No console certificates are shipped with this build.\nvoid EnsureDefaultCertificates() {}\n', text, flags=re.S)
if k != 1:
    raise SystemExit('trust_chain: не та версия')
trust.write_text(text, encoding='utf-8', newline='\n')

cm = core / 'CMakeLists.txt'
text = cm.read_text(encoding='utf-8')
text = re.sub(r'\s*hle/service/http/ctr-common-1-(?:cert|key)\.h', '', text)
cm.write_text(text, encoding='utf-8', newline='\n')
print('убрано: ключи, сертификат ClCertA, цепочка сертификатов', n)
