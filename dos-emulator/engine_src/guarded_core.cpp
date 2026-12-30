// Единственное место с try: волокно внутри try останавливать нельзя, а процессор его и не останавливает.
#include "dosbox.h"
#include "cpu.h"
#include "paging.h"
#include "mem.h"
Bitu core_fault_code;
static Bits Guarded_Run(void) {
	try { return (*cpudecoder)(); }
	catch (GuestPageFaultException& pf) { core_fault_code = pf.faultcode; }
	return -0x7FFFFFF0;
}
// Указатель, а не прямой вызов: иначе сборщик встроит try туда, где волокно останавливается.
Bits (*volatile Guarded_Core)(void) = Guarded_Run;
