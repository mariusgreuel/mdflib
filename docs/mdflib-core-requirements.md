# mdflib Core Requirements

* Implement a MDF library called mdflib for reading and writing MDF 3.x and 4.x files
* Read specification `MDF-Specification-3.3.1.md` and `ASAM\_MDF\_File-Format-Specification\_BS\_V4-3-0.md`
* Use C++ 20, CMake
* Use C++ libraries for XML and compression
* Support both Windows, Linux, macOS, fallback to C++ standard library only
* Support both little-endian and big-endian CPUs
* Must have a simple, unified progamming interface for both v3.x and v4.x, hide the MDF3 and MDF4 implementation in the detail namespace.
* Programming interface shall provide access to partial data and raw, such as from sample (or time) x to y, raw value or physical (converted) value, or text (verb) where appropriate.
* Use C++ types when appropriate, such as `std::chrono::time\_point`
* State of the art code, well structured and clean, fully tested using Google Test
* Reader/Writers must support a cancellation token
* Must be high-performance. File size may exceed available RAM size. Hint: For 64-bit OS, use memory-mapped files for performance
* Focus on read/write data. Zipped blocks are important. Special ECU features such as CAN frames have low prio.
* Put libraries into submodules
* Do not guess error codes, use std::error\_code to store system specifc error codes and obtain messages
* Use exceptions on fatal errors, such as file IO errors.
* Be robust when unknown blocks are encountered or files written with a future versions are read. Provide information about parser error via abstract logging interface.
