/*
 * Storage-overhead experiment (included at the end of routing_filter.c).
 *
 * Counts the index pages and the filter (bucket) pages of one routing filter.
 * The index pages are contiguous at filter->addr and hold one address per
 * bucket group; each address points into a filter page. Filter pages are
 * filled in index order, so counting address-page changes counts the distinct
 * filter pages. Only index pages are read.
 */
void
storage_report_filter_count(cache                *cc,
                            routing_config       *cfg,
                            const routing_filter *filter,
                            uint64               *index_pages,
                            uint64               *filter_pages);

void
storage_report_filter_count(cache                *cc,
                            routing_config       *cfg,
                            const routing_filter *filter,
                            uint64               *index_pages,
                            uint64               *filter_pages)
{
   *index_pages  = 0;
   *filter_pages = 0;
   if (filter->addr == 0 || filter->num_fingerprints == 0) {
      return;
   }

   uint64 page_size = cache_config_page_size(cfg->cache_cfg);
   /* Same sizing rule as routing_filter_add() in both trees. */
   uint32 log_num_buckets = 31 - __builtin_clz(filter->num_fingerprints);
   if (log_num_buckets < cfg->log_index_size) {
      log_num_buckets = cfg->log_index_size;
   }
   uint64 num_indices = 1ULL << (log_num_buckets - cfg->log_index_size);
#ifdef HASH_SIZE
   uint64 addrs_per_page = (page_size - IV_SIZE) / sizeof(uint64);
#else
   uint64 addrs_per_page = page_size / sizeof(uint64);
#endif
   uint64 num_index_pages = (num_indices - 1) / addrs_per_page + 1;

   uint64 last_filter_page = 0;
   for (uint64 i = 0; i < num_index_pages; i++) {
      uint64 index_addr = filter->addr + i * page_size;
#ifdef HASH_SIZE
      page_reference ref        = {.addr = index_addr};
      page_handle   *index_page = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_INDEX);
#else
      page_handle *index_page = cache_get(cc, index_addr, TRUE, PAGE_TYPE_FILTER);
#endif
      uint64 first = i * addrs_per_page;
      uint64 end   = first + addrs_per_page;
      if (end > num_indices) {
         end = num_indices;
      }
      for (uint64 idx = first; idx < end; idx++) {
         uint64 raw_addr = ((uint64 *)index_page->data)[idx - first];
         platform_assert(raw_addr != 0);
         uint64 page_addr = raw_addr - raw_addr % page_size;
         if (page_addr != last_filter_page) {
            (*filter_pages)++;
            last_filter_page = page_addr;
         }
      }
      cache_unget(cc, index_page);
   }
   *index_pages = num_index_pages;
}
