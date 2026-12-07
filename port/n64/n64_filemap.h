/*
 * n64_filemap.h - the C library's file calls, pointed at port/n64/discpak.c. No include guard on purpose:
 * n64_libdragon.h takes these away around libdragon's own headers and includes this again afterwards.
 */
#define fopen(path, mode)           disc_fopen(path, mode)
#define fread(out, size, count, f)  disc_fread(out, size, count, f)
#define fwrite(p, size, count, f)   disc_fwrite(p, size, count, f)
#define fgetc(f)                    disc_fgetc(f)
#define fseek(f, off, whence)       disc_fseek(f, off, whence)
#define ftell(f)                    disc_ftell(f)
#define fclose(f)                   disc_fclose(f)
#define fputc(c, f)                 disc_fputc(c, f)
#define fflush(f)                   disc_fflush(f)
#define mkdir(path, mode)           0
#define tmpfile()                   0
void n64_exit(int code);            /* keeps the last message on screen */
#define exit(code)                  n64_exit(code)
