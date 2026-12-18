/*
 * Storage-overhead experiment (included at the end of trunk.c).
 *
 * Walks every live trunk node and records, for each distinct branch, the key
 * ranges in which some pivot still uses it (the same rule as
 * trunk_node_space_use()). Ranges of one branch are merged and only those
 * parts of the branch are counted, so data that compaction has already moved
 * elsewhere is excluded: SplinterDB frees it right away, AuthBKV after its
 * delayed garbage collection. Routing filters referenced by live pivots and
 * subbundles are counted once each.
 */
#include "storage_report_common.h"

void
storage_report_btree_count_range(cache                       *cc,
                                 const btree_config          *cfg,
                                 storage_report_root          root,
                                 slice                        start_key,
                                 slice                        end_key,
                                 storage_report_btree_counts *counts);
void
storage_report_filter_count(cache                *cc,
                            routing_config       *cfg,
                            const routing_filter *filter,
                            uint64               *index_pages,
                            uint64               *filter_pages);
void
storage_report_trunk(trunk_handle *spl);

#define STORAGE_REPORT_LOG_SLOTS          (15)
#define STORAGE_REPORT_SLOTS              (1ULL << STORAGE_REPORT_LOG_SLOTS)
#define STORAGE_REPORT_MAX_RANGES         (1U << 14)
#define STORAGE_REPORT_MAX_BRANCH_RANGES  (1U << 12)
#define STORAGE_REPORT_KEY_BYTES          (64)
#define STORAGE_REPORT_NONE               (0xFFFFFFFFU)

typedef struct storage_report_branch_slot {
   uint64 addr;
#ifdef HASH_SIZE
   char hash[HASH_SIZE];
#endif
   uint32 first_range;
} storage_report_branch_slot;

typedef struct storage_report_range {
   uint32 next;
   uint16 start_len;
   uint16 end_len;
   char   start[STORAGE_REPORT_KEY_BYTES];
   char   end[STORAGE_REPORT_KEY_BYTES];
} storage_report_range;

typedef struct storage_report_filter_slot {
   uint64         addr;
   routing_filter filter;
} storage_report_filter_slot;

typedef struct storage_report_state {
   uint64 trunk_nodes;
   uint64 trunk_nodes_by_height[TRUNK_MAX_HEIGHT];
   uint64 branch_refs;
   uint64 branches;
   uint64 filter_refs;
   uint64 filters;
} storage_report_state;

static storage_report_branch_slot storage_report_branch_set[STORAGE_REPORT_SLOTS];
static storage_report_filter_slot storage_report_filter_set[STORAGE_REPORT_SLOTS];
static storage_report_range       storage_report_ranges[STORAGE_REPORT_MAX_RANGES];
static uint32                     storage_report_num_ranges;
static uint32 storage_report_order[STORAGE_REPORT_MAX_BRANCH_RANGES];
/* Static: the leaf-fill histograms are too large for an enclave stack. */
static storage_report_btree_counts storage_report_totals;
static storage_report_btree_counts storage_report_branch;

static inline uint64
storage_report_slot(uint64 addr)
{
   return ((addr >> 12) * 0x9E3779B97F4A7C15ULL) >> (64 - STORAGE_REPORT_LOG_SLOTS);
}

/* Returns the branch's slot, or STORAGE_REPORT_SLOTS for an empty branch. */
static uint64
storage_report_add_branch(storage_report_state *st, trunk_branch *branch)
{
   if (branch->root_addr == 0) {
      return STORAGE_REPORT_SLOTS;
   }
   st->branch_refs++;
   uint64 slot = storage_report_slot(branch->root_addr);
   while (storage_report_branch_set[slot].addr != 0) {
      if (storage_report_branch_set[slot].addr == branch->root_addr) {
         return slot;
      }
      slot = (slot + 1) % STORAGE_REPORT_SLOTS;
   }
   platform_assert(st->branches < STORAGE_REPORT_SLOTS / 2);
   storage_report_branch_set[slot].addr        = branch->root_addr;
   storage_report_branch_set[slot].first_range = STORAGE_REPORT_NONE;
#ifdef HASH_SIZE
   memcpy(storage_report_branch_set[slot].hash, branch->sig, HASH_SIZE);
#endif
   st->branches++;
   return slot;
}

static void
storage_report_add_range(uint64 slot, const char *start, const char *end, uint64 key_size)
{
   platform_assert(key_size <= STORAGE_REPORT_KEY_BYTES);
   platform_assert(storage_report_num_ranges < STORAGE_REPORT_MAX_RANGES);
   uint32                index = storage_report_num_ranges++;
   storage_report_range *range = &storage_report_ranges[index];
   memcpy(range->start, start, key_size);
   memcpy(range->end, end, key_size);
   range->start_len = (uint16)key_size;
   range->end_len   = (uint16)key_size;
   range->next      = storage_report_branch_set[slot].first_range;
   storage_report_branch_set[slot].first_range = index;
}

static void
storage_report_add_filter(storage_report_state *st, routing_filter *filter)
{
   if (filter->addr == 0) {
      return;
   }
   st->filter_refs++;
   uint64 slot = storage_report_slot(filter->addr);
   while (storage_report_filter_set[slot].addr != 0) {
      if (storage_report_filter_set[slot].addr == filter->addr) {
         return;
      }
      slot = (slot + 1) % STORAGE_REPORT_SLOTS;
   }
   platform_assert(st->filters < STORAGE_REPORT_SLOTS / 2);
   storage_report_filter_set[slot].addr   = filter->addr;
   storage_report_filter_set[slot].filter = *filter;
   st->filters++;
}

#ifdef HASH_SIZE
static bool
storage_report_trunk_node(trunk_handle *spl, page_reference *ref, void *arg)
{
   page_handle *node = trunk_node_get(spl, ref);
#else
static bool
storage_report_trunk_node(trunk_handle *spl, uint64 addr, void *arg)
{
   page_handle *node = trunk_node_get(spl, addr);
#endif
   storage_report_state *st     = (storage_report_state *)arg;
   uint16                height = trunk_height(spl, node);
   platform_assert(height < TRUNK_MAX_HEIGHT);
   st->trunk_nodes++;
   st->trunk_nodes_by_height[height]++;

   uint16 num_pivot_keys = trunk_num_pivot_keys(spl, node);
   uint16 num_children   = trunk_num_children(spl, node);
   for (uint16 branch_no = trunk_start_branch(spl, node);
        branch_no != trunk_end_branch(spl, node);
        branch_no = trunk_add_branch_number(spl, branch_no, 1))
   {
      uint64 slot =
         storage_report_add_branch(st, trunk_get_branch(spl, node, branch_no));
      if (slot == STORAGE_REPORT_SLOTS) {
         continue;
      }
      /* Same live-range rule as trunk_node_space_use(). */
      char *start_key = NULL;
      for (uint16 pivot_no = 0; pivot_no < num_pivot_keys; pivot_no++) {
         if (pivot_no != num_children
             && trunk_branch_live_for_pivot(spl, node, branch_no, pivot_no))
         {
            if (start_key == NULL) {
               start_key = trunk_get_pivot(spl, node, pivot_no);
            }
         } else if (start_key != NULL) {
            storage_report_add_range(slot,
                                     start_key,
                                     trunk_get_pivot(spl, node, pivot_no),
                                     trunk_key_size(spl));
            start_key = NULL;
         }
      }
   }

   for (uint16 pivot_no = 0; pivot_no < num_children; pivot_no++) {
      trunk_pivot_data *pdata = trunk_get_pivot_data(spl, node, pivot_no);
      storage_report_add_filter(st, &pdata->filter);
   }
   for (uint16 filter_no = trunk_start_sb_filter(spl, node);
        filter_no != trunk_end_sb_filter(spl, node);
        filter_no = trunk_add_subbundle_filter_number(spl, filter_no, 1))
   {
      storage_report_add_filter(st, trunk_get_sb_filter(spl, node, filter_no));
   }

   trunk_node_unget(spl, &node);
   return TRUE;
}

static inline slice
storage_report_range_start(uint32 index)
{
   return slice_create(storage_report_ranges[index].start_len,
                       storage_report_ranges[index].start);
}

static inline slice
storage_report_range_end(uint32 index)
{
   return slice_create(storage_report_ranges[index].end_len,
                       storage_report_ranges[index].end);
}

void
storage_report_trunk(trunk_handle *spl)
{
   const btree_config  *bcfg = &spl->cfg.btree_cfg;
   storage_report_state st;
   memset(&st, 0, sizeof(st));
   memset(storage_report_branch_set, 0, sizeof(storage_report_branch_set));
   memset(storage_report_filter_set, 0, sizeof(storage_report_filter_set));
   storage_report_num_ranges = 0;

   platform_default_log("STORAGE_REPORT system=%s fanout=%lu "
                        "max_branches_per_node=%lu max_pivot_keys=%lu "
                        "key_size=%lu\n",
                        STORAGE_REPORT_SYSTEM,
                        (uint64)spl->cfg.fanout,
                        (uint64)spl->cfg.max_branches_per_node,
                        (uint64)spl->cfg.max_pivot_keys,
                        (uint64)trunk_key_size(spl));

   trunk_for_each_node(spl, storage_report_trunk_node, &st);
   platform_default_log("STORAGE_REPORT trunk_nodes=%lu trunk_height=%lu\n",
                        st.trunk_nodes,
                        (uint64)trunk_tree_height(spl));
   for (uint16 h = 0; h < TRUNK_MAX_HEIGHT; h++) {
      if (st.trunk_nodes_by_height[h] != 0) {
         platform_default_log("STORAGE_REPORT trunk_nodes_height_%u=%lu\n",
                              h,
                              st.trunk_nodes_by_height[h]);
      }
   }

   storage_report_btree_counts *totals = &storage_report_totals;
   storage_report_btree_counts *branch = &storage_report_branch;
   memset(totals, 0, sizeof(*totals));
   uint64 live_ranges = 0;
   for (uint64 slot = 0; slot < STORAGE_REPORT_SLOTS; slot++) {
      if (storage_report_branch_set[slot].addr == 0) {
         continue;
      }
      /* Sort this branch's ranges by start key (insertion sort; few ranges). */
      uint32 n = 0;
      for (uint32 r = storage_report_branch_set[slot].first_range;
           r != STORAGE_REPORT_NONE;
           r = storage_report_ranges[r].next)
      {
         platform_assert(n < STORAGE_REPORT_MAX_BRANCH_RANGES);
         storage_report_order[n++] = r;
      }
      for (uint32 i = 1; i < n; i++) {
         for (uint32 j = i;
              j > 0
              && btree_key_compare(bcfg,
                                   storage_report_range_start(storage_report_order[j - 1]),
                                   storage_report_range_start(storage_report_order[j]))
                    > 0;
              j--)
         {
            uint32 tmp                  = storage_report_order[j];
            storage_report_order[j]     = storage_report_order[j - 1];
            storage_report_order[j - 1] = tmp;
         }
      }

#ifdef HASH_SIZE
      page_reference root = {.addr = storage_report_branch_set[slot].addr};
      memcpy(root.hash, storage_report_branch_set[slot].hash, HASH_SIZE);
#   define STORAGE_REPORT_ROOT (&root)
#else
#   define STORAGE_REPORT_ROOT (storage_report_branch_set[slot].addr)
#endif
      /* Merge overlapping or adjacent ranges, then count each merged range. */
      memset(branch, 0, sizeof(*branch));
      uint32 merged = 0;
      uint32 i      = 0;
      while (i < n) {
         slice start = storage_report_range_start(storage_report_order[i]);
         slice end   = storage_report_range_end(storage_report_order[i]);
         for (i++; i < n
                   && btree_key_compare(
                         bcfg, storage_report_range_start(storage_report_order[i]), end)
                         <= 0;
              i++)
         {
            slice next_end = storage_report_range_end(storage_report_order[i]);
            if (btree_key_compare(bcfg, next_end, end) > 0) {
               end = next_end;
            }
         }
         storage_report_btree_count_range(
            spl->cc, bcfg, STORAGE_REPORT_ROOT, start, end, branch);
         merged++;
      }
#undef STORAGE_REPORT_ROOT
      live_ranges += merged;

      uint64 pages = 0;
      for (uint16 h = 0; h < BTREE_MAX_HEIGHT; h++) {
         pages += branch->pages_by_height[h];
         totals->pages_by_height[h] += branch->pages_by_height[h];
      }
      for (uint64 k = 0; k < STORAGE_REPORT_FILL_BUCKETS; k++) {
         totals->leaves_by_tuples[k] += branch->leaves_by_tuples[k];
      }
      totals->tuples += branch->tuples;
      platform_default_log("STORAGE_REPORT_BRANCH root=%lu ranges=%u "
                           "merged_ranges=%u pages=%lu leaf_pages=%lu tuples=%lu\n",
                           storage_report_branch_set[slot].addr,
                           n,
                           merged,
                           pages,
                           branch->pages_by_height[0],
                           branch->tuples);
   }
   for (uint64 k = 0; k < STORAGE_REPORT_FILL_BUCKETS; k++) {
      if (totals->leaves_by_tuples[k] != 0) {
         platform_default_log("STORAGE_REPORT_LEAF_FILL tuples=%lu leaves=%lu\n",
                              k,
                              totals->leaves_by_tuples[k]);
      }
   }

   uint64 branch_pages = 0;
   for (uint16 h = 0; h < BTREE_MAX_HEIGHT; h++) {
      branch_pages += totals->pages_by_height[h];
   }
   platform_default_log("STORAGE_REPORT branch_refs=%lu branches=%lu "
                        "live_ranges=%lu branch_pages=%lu branch_leaf_pages=%lu "
                        "branch_index_pages=%lu branch_tuples=%lu\n",
                        st.branch_refs,
                        st.branches,
                        live_ranges,
                        branch_pages,
                        totals->pages_by_height[0],
                        branch_pages - totals->pages_by_height[0],
                        totals->tuples);
   for (uint16 h = 0; h < BTREE_MAX_HEIGHT; h++) {
      if (totals->pages_by_height[h] != 0) {
         platform_default_log("STORAGE_REPORT branch_pages_height_%u=%lu\n",
                              h,
                              totals->pages_by_height[h]);
      }
   }

   uint64 filter_index_pages = 0;
   uint64 filter_pages       = 0;
   uint64 fingerprints       = 0;
   uint64 unique             = 0;
   for (uint64 slot = 0; slot < STORAGE_REPORT_SLOTS; slot++) {
      if (storage_report_filter_set[slot].addr == 0) {
         continue;
      }
      routing_filter *filter = &storage_report_filter_set[slot].filter;
      uint64          index_pages;
      uint64          pages;
      storage_report_filter_count(
         spl->cc, &spl->cfg.filter_cfg, filter, &index_pages, &pages);
      filter_index_pages += index_pages;
      filter_pages += pages;
      fingerprints += filter->num_fingerprints;
      unique += filter->num_unique;
   }
   platform_default_log("STORAGE_REPORT filter_refs=%lu filters=%lu "
                        "filter_index_pages=%lu filter_pages=%lu "
                        "filter_fingerprints=%lu filter_unique=%lu\n",
                        st.filter_refs,
                        st.filters,
                        filter_index_pages,
                        filter_pages,
                        fingerprints,
                        unique);
}
