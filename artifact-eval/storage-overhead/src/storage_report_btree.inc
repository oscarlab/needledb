/*
 * Storage-overhead experiment (included at the end of btree.c).
 *
 * Counts the pages of one B-tree that cover the key range [start, end), by
 * height, and the tuples in those leaves. Only the live key ranges of a
 * branch may be walked: when compaction finishes with part of a shared
 * branch, SplinterDB frees the extents of that key range while the branch's
 * index nodes still point into it. Every node is read through the normal
 * B-tree accessor, so in AuthBKV each page is also authenticated against the
 * tag held by its parent.
 */
#include "storage_report_common.h"

void
storage_report_btree_count_range(cache                       *cc,
                                 const btree_config          *cfg,
                                 storage_report_root          root,
                                 slice                        start_key,
                                 slice                        end_key,
                                 storage_report_btree_counts *counts);

static uint64 storage_report_empty_leaves_logged;

static void
storage_report_btree_count_node(cache                       *cc,
                                const btree_config          *cfg,
                                btree_node                  *node,
                                slice                        start_key,
                                slice                        end_key,
                                storage_report_btree_counts *counts)
{
#ifdef HASH_SIZE
   btree_node_get(cc, cfg, node, PAGE_TYPE_BRANCH, NULL);
   uint64 addr = node->ref.addr;
#else
   btree_node_get(cc, cfg, node, PAGE_TYPE_BRANCH);
   uint64 addr = node->addr;
#endif
   uint8 height = btree_height(node->hdr);
   platform_assert(height < BTREE_MAX_HEIGHT);
   counts->pages_by_height[height]++;

   table_index num_entries = btree_num_entries(node->hdr);
   if (height == 0) {
      /* A live leaf is never empty; an empty one means a freed page. */
      if (num_entries == 0 && storage_report_empty_leaves_logged < 8) {
         storage_report_empty_leaves_logged++;
         platform_default_log("STORAGE_REPORT_EMPTY_LEAF addr=%lu\n", addr);
      }
      counts->tuples += num_entries;
      counts->leaves_by_tuples[num_entries < STORAGE_REPORT_FILL_BUCKETS
                                  ? num_entries
                                  : STORAGE_REPORT_FILL_BUCKETS - 1]++;
   } else {
      /* Child k covers [pivot k, pivot k+1); pivot 0 is treated as -inf. */
      for (table_index k = 0; k < num_entries; k++) {
         if (k + 1 < num_entries
             && btree_key_compare(
                   cfg, btree_get_pivot(cfg, node->hdr, k + 1), start_key)
                   <= 0)
         {
            continue; /* child ends at or before start_key */
         }
         if (k > 0
             && btree_key_compare(cfg, btree_get_pivot(cfg, node->hdr, k), end_key)
                   >= 0)
         {
            break; /* child starts at or after end_key */
         }
         btree_node child;
         memset(&child, 0, sizeof(child));
#ifdef HASH_SIZE
         child.ref = btree_get_child_ref(cfg, node->hdr, k);
#else
         child.addr = btree_get_child_addr(cfg, node->hdr, k);
#endif
         storage_report_btree_count_node(
            cc, cfg, &child, start_key, end_key, counts);
      }
   }
   btree_node_unget(cc, cfg, node);
}

void
storage_report_btree_count_range(cache                       *cc,
                                 const btree_config          *cfg,
                                 storage_report_root          root,
                                 slice                        start_key,
                                 slice                        end_key,
                                 storage_report_btree_counts *counts)
{
   btree_node node;
   memset(&node, 0, sizeof(node));
#ifdef HASH_SIZE
   node.ref = *root;
#else
   node.addr = root;
#endif
   storage_report_btree_count_node(cc, cfg, &node, start_key, end_key, counts);
}
