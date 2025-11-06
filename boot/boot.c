#include "boot.h"
#include <assert.h>

void load_kernel() {
  Elf32_Ehdr *elf = (void *)0x8000;
  copy_from_disk(elf, 255 * SECTSIZE, SECTSIZE);
  Elf32_Phdr *ph, *eph;
  ph = (void*)((uint32_t)elf + elf->e_phoff);//Program Header Table
  eph = ph + elf->e_phnum;
  for (; ph < eph; ph++) {
    if (ph->p_type == PT_LOAD) {
      void* memory_offset=(void*)ph->p_vaddr;
      memcpy(memory_offset,(void*)((uint32_t)elf + ph->p_offset),ph->p_filesz);
      if(ph->p_memsz>ph->p_filesz){
         memset((void *)(ph->p_vaddr + ph->p_filesz), 0, ph->p_memsz - ph->p_filesz);
      }
    }
  }
  uint32_t entry = elf->e_entry; 
  ((void(*)())entry)();
}