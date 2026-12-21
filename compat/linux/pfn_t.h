/* compat shim: pfn_t was removed upstream (v6.17); vmf_insert_mixed() takes a plain PFN */
#ifndef PVR_COMPAT_PFN_T_H
#define PVR_COMPAT_PFN_T_H
#include <linux/mm.h>
typedef unsigned long pfn_t;
#define pfn_to_pfn_t(pfn)		((pfn_t)(pfn))
#define page_to_pfn_t(page)		((pfn_t)page_to_pfn(page))
#define phys_to_pfn_t(addr, flags)	((pfn_t)PHYS_PFN(addr))
#define pfn_t_to_pfn(pfn)		((unsigned long)(pfn))
#define pfn_t_to_page(pfn)		pfn_to_page(pfn)
#define pfn_t_valid(pfn)		pfn_valid(pfn)
#endif
