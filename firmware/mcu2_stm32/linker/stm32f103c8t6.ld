/*Flash 64 KB: dải địa chỉ từ 0x0800 0000 đến 0x0800 FFFF (0x0800 0000 + 0x10000 - 1 = 0x0800 FFFF)
  SRAM 20 KB: dải địa chỉ từ 0x2000 0000 đến 0x2000 4FFF (0x2000 0000 + 0x5000 - 1 = 0x2000 4FFF)*/
ENTRY(Reset_Handler) /*khai báo hàm đầu tiên chương trình thực thi là Reset_Handler*/
_estack = ORIGIN(SRAM) + LENGTH(SRAM); /*địa chỉ kết thúc của stack (SRAM)*/
_Min_Heap_Size = 0x200; 
_Min_Stack_Size = 0x400; 
MEMORY /*khai báo memory map*/
{
  SRAM    (xrw)    : ORIGIN = 0x20000000,   LENGTH = 20K
  FLASH    (rx)    : ORIGIN = 0x08000000,   LENGTH = 64K
}
SECTIONS
{
    /*Vector table bắt buộc nằm ngay byte đầu tiên của Flash*/
  .isr_vector :
  {
    . = ALIGN(4); /*chèn thêm các byte đệm (padding) để đẩy mốc _ebss tròn 1 word (4 byte)*/
    KEEP(*(.isr_vector)) 
    . = ALIGN(4);
  } >FLASH
  /*Code và các hằng số nên nằm cố định trên Flash để tiết kiệm RAM*/
  .text :
  {
    . = ALIGN(4);
    *(.text)           
    *(.text*)          
    *(.glue_7)         
    *(.glue_7t)        
    *(.eh_frame)
    KEEP (*(.init))
    KEEP (*(.fini))
    . = ALIGN(4);
    _etext = .;        
  } >FLASH
  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)         
    *(.rodata*)        
    . = ALIGN(4);
  } >FLASH
  .ARM.extab :
  { 
    . = ALIGN(4);
    *(.ARM.extab* .gnu.linkonce.armextab.*)
    . = ALIGN(4);
  } >FLASH
  .ARM : 
  {
    . = ALIGN(4);
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
    . = ALIGN(4);
  } >FLASH
  .preinit_array : 
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__preinit_array_start = .);
    KEEP (*(.preinit_array*))
    PROVIDE_HIDDEN (__preinit_array_end = .);
    . = ALIGN(4);
  } >FLASH
  .init_array : 
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__init_array_start = .);
    KEEP (*(SORT(.init_array.*)))
    KEEP (*(.init_array*))
    PROVIDE_HIDDEN (__init_array_end = .);
    . = ALIGN(4);
  } >FLASH
  .fini_array : 
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__fini_array_start = .);
    KEEP (*(SORT(.fini_array.*)))
    KEEP (*(.fini_array*))
    PROVIDE_HIDDEN (__fini_array_end = .);
    . = ALIGN(4);
  } >FLASH
  _sidata = LOADADDR(.data); /*địa chỉ trên Flash lưu giá trị khởi tạo ban đầu*/
  /*Biến toàn cục/static có giá trị khởi tạo khác 0 phải lưu trên Flash để không bị mất
    khi tắt nguồn, nhưng khi chạy phải chép sang SRAM mới sửa giá trị được*/
  .data :
  {
    . = ALIGN(4);
    _sdata = .; /*địa chỉ bắt đầu của vùng .data trên SRAM*/     
    *(.data)           
    *(.data*)          
    *(.RamFunc)        
    *(.RamFunc*)       
    . = ALIGN(4);
    _edata = .; /*địa chỉ kết thúc của vùng .data trên SRAM*/       
  } >SRAM AT> FLASH
  . = ALIGN(4);
  /*Biến toàn cục/static không khởi tạo hoặc bằng 0 chỉ cần đánh dấu kích thước 
    trên SRAM để startup.c tự điền 0 lúc khởi động*/
  .bss :
  {
    _sbss = .;         
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;         
    __bss_end__ = _ebss;
  } >SRAM
  /*Heap (vùng nhớ động) phục vụ cấp phát động malloc, calloc,...*/
  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE ( end = . );
    PROVIDE ( _end = . );
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >SRAM
  /DISCARD/ :
  {
    libc.a ( * )
    libm.a ( * )
    libgcc.a ( * )
  }
  .ARM.attributes 0 : { *(.ARM.attributes) }
}