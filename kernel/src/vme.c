#include "klib.h"
#include "vme.h"
#include "proc.h"

static TSS32 tss;

typedef union free_page {
  union free_page *next;
  char buf[PGSIZE];
} page_t;

page_t *free_page_list;


void init_gdt() {
  static SegDesc gdt[NR_SEG];
  gdt[SEG_KCODE] = SEG32(STA_X | STA_R,   0,     0xffffffff, DPL_KERN);
  gdt[SEG_KDATA] = SEG32(STA_W,           0,     0xffffffff, DPL_KERN);
  gdt[SEG_UCODE] = SEG32(STA_X | STA_R,   0,     0xffffffff, DPL_USER);
  gdt[SEG_UDATA] = SEG32(STA_W,           0,     0xffffffff, DPL_USER);
  gdt[SEG_TSS]   = SEG16(STS_T32A,     &tss,  sizeof(tss)-1, DPL_KERN);
  set_gdt(gdt, sizeof(gdt[0]) * NR_SEG);
  set_tr(KSEL(SEG_TSS));
}

void set_tss(uint32_t ss0, uint32_t esp0) {
  tss.ss0 = ss0;
  tss.esp0 = esp0;
}

static PD kpd;//Page Directory
static PT kpt[PHY_MEM / PT_SIZE] __attribute__((used));//Page Table Array
static size_t pm_ref[PHY_MEM / PGSIZE];

// WEEK3-virtual-memory

void init_page() {
  extern char end;
  panic_on((size_t)(&end) >= KER_MEM - PGSIZE, "Kernel too big (MLE)");
  static_assert(sizeof(PTE) == 4, "PTE must be 4 bytes");
  static_assert(sizeof(PDE) == 4, "PDE must be 4 bytes");
  static_assert(sizeof(PT) == PGSIZE, "PT must be one page");
  static_assert(sizeof(PD) == PGSIZE, "PD must be one page");


  // init kpd and kpt, identity mapping of [0 (or 4096), PHY_MEM)
  for (int i = 0; i < PHY_MEM / PT_SIZE; i++) {
    kpd.pde[i].val = MAKE_PDE(&kpt[i], PTE_P | PTE_W);
    for (int j = 0; j < NR_PTE; j++) {
      kpt[i].pte[j].val = MAKE_PTE(((i<<DIR_SHIFT) | (j<<TBL_SHIFT)), (PTE_P | PTE_W));
    }
  }
  kpt[0].pte[0].val = 0;

  set_cr3(&kpd);
  set_cr0(get_cr0() | CR0_PG);

  // init free memory at [KER_MEM, PHY_MEM), a heap for kernel
  for (size_t pa = KER_MEM; pa < PHY_MEM; pa += PGSIZE) {
    page_t *p = (page_t*)pa;
    p->next = free_page_list;
    free_page_list = p;
  }

  for (size_t i = 0; i < PHY_MEM / PGSIZE; i++) {
    pm_ref[i] = 0;
  }

  // map mmio
  for (uint32_t va = VIR_MEM; va < MMIO_MEM; va += PGSIZE) {
    PTE *pte = vm_walkpte(&kpd, va, PTE_P | PTE_W);
    assert(pte);
    pte->val = MAKE_PTE(va, PTE_P | PTE_W);
  }
}

void *kalloc() {
  // WEEK3-virtual-memory: alloc a page from kernel heap, abort when heap empty
  if(free_page_list==NULL){
    assert(0);
  }
  page_t *page = free_page_list;
  pm_ref[PA2PGID(page)] = 1;
  free_page_list=free_page_list->next;
  memset(page,0,PGSIZE);
  return page;
}

void kfree(void *ptr) {
  // WEEK3-virtual-memory: free a page to kernel heap
  // you can just do nothing :)
  page_t *page = (page_t *)ptr;
  pm_ref[PA2PGID(page)]--;
  if(PA2PGID(page)==0){
    memset(ptr, 0, PGSIZE);
    page->next = free_page_list;
    free_page_list = page;
  }
}

PD *vm_alloc() {
  // WEEK3-virtual-memory: alloc a new pgdir, map memory under PHY_MEM identityly
  PD *pgdir=(PD *)kalloc();
  for(int i = 0; i < PHY_MEM / PT_SIZE; i++) {
    pgdir->pde[i].val = MAKE_PDE(kpt + i, 3);
  }

  for(int i = PHY_MEM / PT_SIZE; i < NR_PDE; i++) {
    pgdir->pde[i].val = 0;
  }
  for (size_t i = VIR_MEM; i < MMIO_MEM; i += PGSIZE) {
    PTE *pte = vm_walkpte(pgdir, i, PTE_P | PTE_W);
    pte->val = MAKE_PTE(i, PTE_P | PTE_W);
  }
  return pgdir;
}

void vm_teardown(PD *pgdir) {
  //WEEK3-virtual-memory: free all pages mapping above PHY_MEM in pgdir, then free itself
   for (int i = PHY_MEM / PT_SIZE; i < NR_PDE; i++) {
    // unmap the PT
    if (!(pgdir->pde[i].present)) {
      continue;
    }
    // free the physical page
    for (int j = 0; j < NR_PTE; j++) {
      if (PDE2PT(pgdir->pde[i])->pte[j].val & PTE_P) {
        kfree(PTE2PG(PDE2PT(pgdir->pde[i])->pte[j]));
      }
    }
    // free the PT
    kfree(PDE2PT(pgdir->pde[i]));
  }
  kfree(pgdir);
}

PD *vm_curr() {
  return (PD*)PAGE_DOWN(get_cr3());
}

PTE *vm_walkpte(PD *pgdir, size_t va, int prot) {
  // return the pointer of PTE which match va
  PDE *pde = &pgdir->pde[ADDR2DIR(va)];

  // if not exist (PDE of va is empty) and !(prot&1), return NULL
  if (!(pde->val & PTE_P) && !(prot & PTE_P)) {
    return NULL;
  }

  // if not exist (PDE of va is empty) and prot&1, alloc PT and fill the PDE
  if (!(pde->val & PTE_P) && (prot & PTE_P)) {
    PT *pt = kalloc();
    pde->val = MAKE_PDE(pt, prot);
    return (PTE*)(pt->pte + ADDR2TBL(va));
  }

  // remember to let pde's prot |= prot, but not pte
  pde->val |= prot;
  assert((prot & ~7) == 0);
  return (PTE*)(PDE2PT(*pde)->pte + ADDR2TBL(va));
}

void *vm_walk(PD *pgdir, size_t va, int prot) {
  // translate va to pa
  PTE *pte = vm_walkpte(pgdir, va, prot);

  // if prot&1 and prot voilation ((pte->val & prot & 7) != prot), call vm_pgfault
  if ((prot & PTE_P) && ((pte->val & prot & 7) != prot)) {
    vm_pgfault(va, 0);
  }
  
  // if va is not mapped and !(prot&1), return NULL
  if (pte == NULL && !(prot & PTE_P)) {
    return NULL;
  }

  return (void*)(PTE2PG(*pte) + ADDR2OFF(va));
}

void vm_map(PD *pgdir, size_t va, size_t len, int prot) {
  // WEEK3-virtual-memory: map [PAGE_DOWN(va), PAGE_UP(va+len)) at pgdir, with prot
  // if have already mapped pages, just let pte->prot |= prot
  assert(prot & PTE_P);
  assert((prot & ~7) == 0);
  size_t start = PAGE_DOWN(va);
  size_t end = PAGE_UP(va + len);
  assert(end >= start);

  for(int i=start;i<end;i+=PGSIZE){
    PTE* pte=vm_walkpte(pgdir,i,prot);
    if (pte->present) {
      pte->val |= prot;
    } else {
      PTE* new_pte = (PTE *)kalloc();
      pte->val = MAKE_PTE(new_pte, prot);
    }
    pte->cow = pte->read_write;
  }
}

void vm_unmap(PD *pgdir, size_t va, size_t len) {
  // WEEK3-virtual-memory: unmap and free [va, va+len) at pgdir
  // you can just do nothing :)
  assert(ADDR2OFF(va) == 0);
  assert(ADDR2OFF(len) == 0);
  for(size_t i=va;i<va+len;i+=PGSIZE){
    PTE *pte = vm_walkpte(pgdir, i, 0);
    if(pte->present){
      kfree(vm_walk(pgdir, i, PTE_P));
    }
    pte->val=0;
  }
  if (pgdir == vm_curr()) {
    set_cr3(pgdir);
  }
}

void vm_copycurr(PD *pgdir) {
  // WEEK4-process-api: copy memory mapped in curr pd to pgdir
  for(size_t addr=PHY_MEM;addr<USR_MEM;addr+=PGSIZE){
    PTE *pg_old=vm_walkpte(vm_curr(),addr,0);
    if (pg_old == NULL || !(pg_old->val & PTE_P)) {
      continue;
    }
    int port = pg_old->val & 7;
    PTE* pg_new = vm_walkpte(pgdir, addr, port | PTE_W);
    pg_old->read_write = 0;
    pg_new->val=pg_old->val;
    pm_ref[PA2PGID(PTE2PG(*pg_new))]++;
  }

  for (size_t addr = USR_MEM; addr < VIR_MEM; addr += PGSIZE) {
    PTE *pte = vm_walkpte(vm_curr(), addr, 0);
    if (pte == NULL || !(pte->val & PTE_P)) {
      continue;
    }

    int port = pte->val & 7;
    void *pa = vm_walk(vm_curr(), addr, port);
    pm_ref[PA2PGID(pa)]++;
    PTE* new_pte = vm_walkpte(pgdir, addr, port);
    *new_pte = *pte;
  }

}

// WEEK6-sychronization
void vm_pgfault(size_t va, int errcode) {
  if (errcode & 2) { // write error
    PD *pgdir = vm_curr();
    PTE *pte = vm_walkpte(pgdir, va, 0);
    // Cases that are not real cow: goto bad
    if (pte == NULL || !(pte->val & PTE_P) || !pte->cow) {
      goto bad;
    }
    // Copy on Write: allocates a new physical page and copies the contents of the original page to the new page
    pte->read_write = 1;
    if (pm_ref[PA2PGID(PTE2PG(*pte))] > 1) {
      --pm_ref[PA2PGID(PTE2PG(*pte))];
      void *pa = kalloc();
      memcpy(pa, PTE2PG(*pte), PGSIZE);
      pte->page_frame = (size_t)pa >> 12;
      pte->cow = pte->read_write;
    }
    
  } else {
    goto bad;
  }
  set_cr3(vm_curr());
  return;
bad:
  printf("pagefault @ 0x%p, errcode = %d\n", va, errcode);
  panic("pgfault");
}

void *mmio_map_region(uint32_t pa, uint32_t size){ 
  // WEEK12-network
  // Reserve size bytes in the DEVSPACE region. 
  // Return the base of the reserved region.  size does *not*
  // have to be multiple of PGSIZE. 
  return (void*)pa;
}

