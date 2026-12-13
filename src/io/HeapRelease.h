#pragma once

// 把已经 free 掉的堆页还给操作系统。
// Windows：_heapmin()（<malloc.h>）。
// glibc：malloc_trim(0)。其它 libc 没有等价接口，调用是空操作。
// glibc 还会在进程启动时把 mmap/trim 阈值钉在 128 KiB。大块释放会把这两个阈值
// 动态抬高，之后的中等分配留在 sbrk 堆里，多文件关闭后私有字节下不来。
// 后台还有文档没 Close 完时不 trim，留给 LoadPipeline::tick 在归零后做。

namespace steplens::io {

// 返回还在后台释放队列里的文档份数。没注册时 releaseFreedHeap 照常回收。
using HeapReleasePendingProbe = int (*)() noexcept;

void setHeapReleasePendingProbe(HeapReleasePendingProbe probe) noexcept;

void releaseFreedHeap() noexcept;

} // namespace steplens::io
