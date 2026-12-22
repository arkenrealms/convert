
/* arken: iconv_open() that also tries the C library's own spelling of a name */
iconv_t readstat_iconv_open(const char *dst_charset, const char *src_charset);
readstat_error_t readstat_convert(char *dst, size_t dst_len, const char *src, size_t src_len, iconv_t converter);
/* Same, but keeps trailing spaces (Stata treats them as significant) */
readstat_error_t readstat_convert_notrim(char *dst, size_t dst_len, const char *src, size_t src_len, iconv_t converter);
