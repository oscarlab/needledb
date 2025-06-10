#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

#define SGX_STATS "/proc/sgx_stats"

const char* sgx_stats_file = "_sgxstats.log";
const char* proc_pid_stats_file = "_procpidstats.log";
const char* diskstats_file = "_diskstats.log";
const char* proc_pid_io_file = "_procpidio.log";
const char* meminfo_file = "_meminfo.log";

FILE* output_fp_sgx_stats = NULL;
FILE* output_fp_proc_pid_stats = NULL;
FILE* output_fp_diskstats = NULL;
FILE* output_fp_proc_pid_io = NULL;
FILE* output_fp_meminfo = NULL;

struct stats {
	unsigned int enclaves_created;
	unsigned int enclaves_released;
	unsigned long pages_added;
	unsigned long pageins;
	unsigned long pageouts;
	unsigned int enclave_pages;
	unsigned int va_pages;
	unsigned int free_pages;
	struct timespec readtime;
};

struct diskstats {
	int major;
	int minor;
	char device_name[64];
	unsigned long reads_completed;
	unsigned long reads_merged;
	unsigned long sectors_read;
	unsigned long time_reading;
	unsigned long writes_completed;
	unsigned long writes_merged;
	unsigned long sectors_written;
	unsigned long time_writing;
	unsigned long ios_in_progress;
	unsigned long time_doing_ios;
	unsigned long weighted_time_doing_ios;
	unsigned long discards_completed;
	unsigned long discards_merged;
	unsigned long sectors_discarded;
	unsigned long time_discarding;
	struct timespec readtime;
};

struct proc_pid_io {
	unsigned long long rchar;
	unsigned long long wchar;
	unsigned long long syscr;
	unsigned long long syscw;
	unsigned long long read_bytes;
	unsigned long long write_bytes;
	unsigned long long cancelled_write_bytes;
	struct timespec readtime;
};

struct meminfo {
	unsigned long long mem_total;
	unsigned long long mem_free;
	unsigned long long mem_available;
	unsigned long long buffers;
	unsigned long long cached;
	unsigned long long swap_cached;
	unsigned long long active;
	unsigned long long inactive;
	unsigned long long active_anon;
	unsigned long long inactive_anon;
	unsigned long long active_file;
	unsigned long long inactive_file;
	unsigned long long unevictable;
	unsigned long long mlocked;
	unsigned long long swap_total;
	unsigned long long swap_free;
	unsigned long long dirty;
	unsigned long long writeback;
	unsigned long long anon_pages;
	unsigned long long mapped;
	unsigned long long shmem;
	unsigned long long slab;
	unsigned long long s_reclaimable;
	unsigned long long s_unreclaim;
	unsigned long long kernel_stack;
	unsigned long long page_tables;
	unsigned long long nfs_unstable;
	unsigned long long bounce;
	unsigned long long writeback_tmp;
	unsigned long long commit_limit;
	unsigned long long committed_as;
	unsigned long long vmalloc_total;
	unsigned long long vmalloc_used;
	unsigned long long vmalloc_chunk;
	unsigned long long hardware_corrupted;
	unsigned long long anon_huge_pages;
	unsigned long long shmem_huge_pages;
	unsigned long long shmem_pmd_mapped;
	unsigned long long cma_total;
	unsigned long long cma_free;
	unsigned long long hugepages_total;
	unsigned long long hugepages_free;
	unsigned long long hugepages_rsvd;
	unsigned long long hugepages_surp;
	unsigned long long hugepagesize;
	unsigned long long direct_map_4k;
	unsigned long long direct_map_2m;
	unsigned long long direct_map_1g;
	struct timespec readtime;
};

struct proc_pid_stats {
	int pid;
	char comm[256];
	char state;
	int ppid;
	int pgrp;
	int session;
	int tty_nr;
	int tpgid;
	unsigned long flags;
	unsigned long minflt;
	unsigned long cminflt;
	unsigned long majflt;
	unsigned long cmajflt;
	unsigned long utime;
	unsigned long stime;
	long cutime;
	long cstime;
	long priority;
	long nice;
	long num_threads;
	long itrealvalue;
	unsigned long long starttime;
	unsigned long vsize;
	long rss;
	unsigned long rsslim;
	struct timespec readtime;
};

void write_file_headers(void)
{
	// Write SGX stats header (9 columns total: timestamp + 8 fields)
	fprintf(output_fp_sgx_stats, "timestamp enclaves_created enclaves_released pages_added pageins pageouts enclave_pages va_pages free_pages\n");
	
	// Write proc PID stats header (11 columns total: timestamp + 10 fields)
	fprintf(output_fp_proc_pid_stats, "timestamp pid state utime stime minflt majflt num_threads vsize rss flags\n");
	
	// Write proc PID I/O header (8 columns total: timestamp + 7 fields)
	fprintf(output_fp_proc_pid_io, "timestamp rchar wchar syscr syscw read_bytes write_bytes cancelled_write_bytes\n");
	
	// Write meminfo header (48 columns total: timestamp + 47 fields)
	fprintf(output_fp_meminfo, "timestamp mem_total mem_free mem_available buffers cached swap_cached active inactive active_anon inactive_anon active_file inactive_file unevictable mlocked swap_total swap_free dirty writeback anon_pages mapped shmem slab s_reclaimable s_unreclaim kernel_stack page_tables nfs_unstable bounce writeback_tmp commit_limit committed_as vmalloc_total vmalloc_used vmalloc_chunk hardware_corrupted anon_huge_pages shmem_huge_pages shmem_pmd_mapped cma_total cma_free hugepages_total hugepages_free hugepages_rsvd hugepages_surp hugepagesize direct_map_4k direct_map_2m direct_map_1g\n");
	
	// Write disk stats header (18 columns total: timestamp + device_name + 16 fields)
	fprintf(output_fp_diskstats, "timestamp device_name reads_completed reads_merged sectors_read time_reading writes_completed writes_merged sectors_written time_writing ios_in_progress time_doing_ios weighted_time_doing_ios discards_completed discards_merged sectors_discarded time_discarding\n");
}

int sgx_stats_read_and_write_to_file(struct stats *stats)
{
	FILE *fp;
	if (!(fp = fopen(SGX_STATS, "ro"))) {
		fprintf(stderr, "failed to read %s\n", SGX_STATS);
		return -1;
	}
	int r = fscanf(fp, "%u %u %lu %lu %lu %u %u %u\n",
		       &stats->enclaves_created, &stats->enclaves_released,
		       &stats->pages_added, &stats->pageins, &stats->pageouts,
		       &stats->enclave_pages, &stats->va_pages,
		       &stats->free_pages);
	fclose(fp);

	r = clock_gettime(CLOCK_MONOTONIC, &stats->readtime);
	if (r) {
		fprintf(stderr, "clock_gettime(3) returned %d, errno %d\n",
			r, errno);
		return r;
	}

	// Write only the raw numbers with timestamp
	fprintf(output_fp_sgx_stats, "%ld.%09ld %u %u %lu %lu %lu %u %u %u\n",
		stats->readtime.tv_sec, stats->readtime.tv_nsec,
		stats->enclaves_created, stats->enclaves_released,
		stats->pages_added, stats->pageins, stats->pageouts,
		stats->enclave_pages, stats->va_pages, stats->free_pages);

	return 0;
}

int diskstats_read_and_write_to_file(struct diskstats *dstats, const char *target_device)
{
	FILE *fp;
	if (!(fp = fopen("/proc/diskstats", "r"))) {
		fprintf(stderr, "failed to read /proc/diskstats\n");
		return -1;
	}
	
	char line[512];
	int found = 0;
	
	// Search for the target device
	while (fgets(line, sizeof(line), fp)) {
		// Try to parse the line for our target device (up to 18 fields for discard support)
		int r = sscanf(line, "%d %d %63s %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu",
			       &dstats->major, &dstats->minor, dstats->device_name,
			       &dstats->reads_completed, &dstats->reads_merged,
			       &dstats->sectors_read, &dstats->time_reading,
			       &dstats->writes_completed, &dstats->writes_merged,
			       &dstats->sectors_written, &dstats->time_writing,
			       &dstats->ios_in_progress, &dstats->time_doing_ios,
			       &dstats->weighted_time_doing_ios,
			       &dstats->discards_completed, &dstats->discards_merged,
			       &dstats->sectors_discarded, &dstats->time_discarding);
		
		// Check if this is our target device (accept 14+ fields for compatibility)
		if (r >= 14 && strcmp(dstats->device_name, target_device) == 0) {
			// If we didn't get discard fields (older kernels), zero them out
			if (r < 18) {
				dstats->discards_completed = 0;
				dstats->discards_merged = 0;
				dstats->sectors_discarded = 0;
				dstats->time_discarding = 0;
			}
			found = 1;
			break;
		}
	}
	fclose(fp);
	
	if (!found) {
		fprintf(stderr, "Device %s not found in /proc/diskstats\n", target_device);
		return -1;
	}

	int r = clock_gettime(CLOCK_MONOTONIC, &dstats->readtime);
	if (r) {
		fprintf(stderr, "clock_gettime(3) returned %d, errno %d\n",
			r, errno);
		return r;
	}

	// Write key disk stats with timestamp (including discard stats)
	fprintf(output_fp_diskstats, "%ld.%09ld %s %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu %lu\n",
		dstats->readtime.tv_sec, dstats->readtime.tv_nsec,
		dstats->device_name, dstats->reads_completed, dstats->reads_merged,
		dstats->sectors_read, dstats->time_reading, dstats->writes_completed,
		dstats->writes_merged, dstats->sectors_written, dstats->time_writing,
		dstats->ios_in_progress, dstats->time_doing_ios, dstats->weighted_time_doing_ios,
		dstats->discards_completed, dstats->discards_merged, dstats->sectors_discarded,
		dstats->time_discarding);

	return 0;
}

int proc_pid_io_read_and_write_to_file(struct proc_pid_io *pio, int target_pid)
{
	char proc_io_path[256];
	snprintf(proc_io_path, sizeof(proc_io_path), "/proc/%d/io", target_pid);
	
	FILE *fp;
	if (!(fp = fopen(proc_io_path, "r"))) {
		fprintf(stderr, "failed to read %s\n", proc_io_path);
		return -1;
	}
	
	char line[256];
	int fields_read = 0;
	
	// Read each line and extract the numeric values
	while (fgets(line, sizeof(line), fp) && fields_read < 7) {
		if (strncmp(line, "rchar:", 6) == 0) {
			sscanf(line, "rchar: %llu", &pio->rchar);
			fields_read++;
		} else if (strncmp(line, "wchar:", 6) == 0) {
			sscanf(line, "wchar: %llu", &pio->wchar);
			fields_read++;
		} else if (strncmp(line, "syscr:", 6) == 0) {
			sscanf(line, "syscr: %llu", &pio->syscr);
			fields_read++;
		} else if (strncmp(line, "syscw:", 6) == 0) {
			sscanf(line, "syscw: %llu", &pio->syscw);
			fields_read++;
		} else if (strncmp(line, "read_bytes:", 11) == 0) {
			sscanf(line, "read_bytes: %llu", &pio->read_bytes);
			fields_read++;
		} else if (strncmp(line, "write_bytes:", 12) == 0) {
			sscanf(line, "write_bytes: %llu", &pio->write_bytes);
			fields_read++;
		} else if (strncmp(line, "cancelled_write_bytes:", 22) == 0) {
			sscanf(line, "cancelled_write_bytes: %llu", &pio->cancelled_write_bytes);
			fields_read++;
		}
	}
	fclose(fp);

	int r = clock_gettime(CLOCK_MONOTONIC, &pio->readtime);
	if (r) {
		fprintf(stderr, "clock_gettime(3) returned %d, errno %d\n",
			r, errno);
		return r;
	}

	// Write only the raw numbers with timestamp
	fprintf(output_fp_proc_pid_io, "%ld.%09ld %llu %llu %llu %llu %llu %llu %llu\n",
		pio->readtime.tv_sec, pio->readtime.tv_nsec,
		pio->rchar, pio->wchar, pio->syscr, pio->syscw,
		pio->read_bytes, pio->write_bytes, pio->cancelled_write_bytes);

	return 0;
}

int meminfo_read_and_write_to_file(struct meminfo *minfo)
{
	FILE *fp;
	if (!(fp = fopen("/proc/meminfo", "r"))) {
		fprintf(stderr, "failed to read /proc/meminfo\n");
		return -1;
	}
	
	char line[256];
	
	// Initialize all fields to 0
	memset(minfo, 0, sizeof(struct meminfo));
	
	// Read each line and extract the numeric values
	while (fgets(line, sizeof(line), fp)) {
		// Parse each field - only extract the numbers
		if (strncmp(line, "MemTotal:", 9) == 0) {
			sscanf(line, "MemTotal: %llu kB", &minfo->mem_total);
		} else if (strncmp(line, "MemFree:", 8) == 0) {
			sscanf(line, "MemFree: %llu kB", &minfo->mem_free);
		} else if (strncmp(line, "MemAvailable:", 13) == 0) {
			sscanf(line, "MemAvailable: %llu kB", &minfo->mem_available);
		} else if (strncmp(line, "Buffers:", 8) == 0) {
			sscanf(line, "Buffers: %llu kB", &minfo->buffers);
		} else if (strncmp(line, "Cached:", 7) == 0) {
			sscanf(line, "Cached: %llu kB", &minfo->cached);
		} else if (strncmp(line, "SwapCached:", 11) == 0) {
			sscanf(line, "SwapCached: %llu kB", &minfo->swap_cached);
		} else if (strncmp(line, "Active(anon):", 13) == 0) {
			sscanf(line, "Active(anon): %llu kB", &minfo->active_anon);
		} else if (strncmp(line, "Active(file):", 13) == 0) {
			sscanf(line, "Active(file): %llu kB", &minfo->active_file);
		} else if (strncmp(line, "Active:", 7) == 0) {
			sscanf(line, "Active: %llu kB", &minfo->active);
		} else if (strncmp(line, "Inactive(anon):", 15) == 0) {
			sscanf(line, "Inactive(anon): %llu kB", &minfo->inactive_anon);
		} else if (strncmp(line, "Inactive(file):", 15) == 0) {
			sscanf(line, "Inactive(file): %llu kB", &minfo->inactive_file);
		} else if (strncmp(line, "Inactive:", 9) == 0) {
			sscanf(line, "Inactive: %llu kB", &minfo->inactive);
		} else if (strncmp(line, "Unevictable:", 12) == 0) {
			sscanf(line, "Unevictable: %llu kB", &minfo->unevictable);
		} else if (strncmp(line, "Mlocked:", 8) == 0) {
			sscanf(line, "Mlocked: %llu kB", &minfo->mlocked);
		} else if (strncmp(line, "SwapTotal:", 10) == 0) {
			sscanf(line, "SwapTotal: %llu kB", &minfo->swap_total);
		} else if (strncmp(line, "SwapFree:", 9) == 0) {
			sscanf(line, "SwapFree: %llu kB", &minfo->swap_free);
		} else if (strncmp(line, "Dirty:", 6) == 0) {
			sscanf(line, "Dirty: %llu kB", &minfo->dirty);
		} else if (strncmp(line, "Writeback:", 10) == 0) {
			sscanf(line, "Writeback: %llu kB", &minfo->writeback);
		} else if (strncmp(line, "AnonPages:", 10) == 0) {
			sscanf(line, "AnonPages: %llu kB", &minfo->anon_pages);
		} else if (strncmp(line, "Mapped:", 7) == 0) {
			sscanf(line, "Mapped: %llu kB", &minfo->mapped);
		} else if (strncmp(line, "Shmem:", 6) == 0) {
			sscanf(line, "Shmem: %llu kB", &minfo->shmem);
		} else if (strncmp(line, "SReclaimable:", 13) == 0) {
			sscanf(line, "SReclaimable: %llu kB", &minfo->s_reclaimable);
		} else if (strncmp(line, "SUnreclaim:", 11) == 0) {
			sscanf(line, "SUnreclaim: %llu kB", &minfo->s_unreclaim);
		} else if (strncmp(line, "Slab:", 5) == 0) {
			sscanf(line, "Slab: %llu kB", &minfo->slab);
		} else if (strncmp(line, "KernelStack:", 12) == 0) {
			sscanf(line, "KernelStack: %llu kB", &minfo->kernel_stack);
		} else if (strncmp(line, "PageTables:", 11) == 0) {
			sscanf(line, "PageTables: %llu kB", &minfo->page_tables);
		} else if (strncmp(line, "NFS_Unstable:", 13) == 0) {
			sscanf(line, "NFS_Unstable: %llu kB", &minfo->nfs_unstable);
		} else if (strncmp(line, "Bounce:", 7) == 0) {
			sscanf(line, "Bounce: %llu kB", &minfo->bounce);
		} else if (strncmp(line, "WritebackTmp:", 13) == 0) {
			sscanf(line, "WritebackTmp: %llu kB", &minfo->writeback_tmp);
		} else if (strncmp(line, "CommitLimit:", 12) == 0) {
			sscanf(line, "CommitLimit: %llu kB", &minfo->commit_limit);
		} else if (strncmp(line, "Committed_AS:", 13) == 0) {
			sscanf(line, "Committed_AS: %llu kB", &minfo->committed_as);
		} else if (strncmp(line, "VmallocTotal:", 13) == 0) {
			sscanf(line, "VmallocTotal: %llu kB", &minfo->vmalloc_total);
		} else if (strncmp(line, "VmallocUsed:", 12) == 0) {
			sscanf(line, "VmallocUsed: %llu kB", &minfo->vmalloc_used);
		} else if (strncmp(line, "VmallocChunk:", 13) == 0) {
			sscanf(line, "VmallocChunk: %llu kB", &minfo->vmalloc_chunk);
		} else if (strncmp(line, "HardwareCorrupted:", 18) == 0) {
			sscanf(line, "HardwareCorrupted: %llu kB", &minfo->hardware_corrupted);
		} else if (strncmp(line, "AnonHugePages:", 14) == 0) {
			sscanf(line, "AnonHugePages: %llu kB", &minfo->anon_huge_pages);
		} else if (strncmp(line, "ShmemHugePages:", 15) == 0) {
			sscanf(line, "ShmemHugePages: %llu kB", &minfo->shmem_huge_pages);
		} else if (strncmp(line, "ShmemPmdMapped:", 15) == 0) {
			sscanf(line, "ShmemPmdMapped: %llu kB", &minfo->shmem_pmd_mapped);
		} else if (strncmp(line, "CmaTotal:", 9) == 0) {
			sscanf(line, "CmaTotal: %llu kB", &minfo->cma_total);
		} else if (strncmp(line, "CmaFree:", 8) == 0) {
			sscanf(line, "CmaFree: %llu kB", &minfo->cma_free);
		} else if (strncmp(line, "HugePages_Total:", 16) == 0) {
			sscanf(line, "HugePages_Total: %llu", &minfo->hugepages_total);
		} else if (strncmp(line, "HugePages_Free:", 15) == 0) {
			sscanf(line, "HugePages_Free: %llu", &minfo->hugepages_free);
		} else if (strncmp(line, "HugePages_Rsvd:", 15) == 0) {
			sscanf(line, "HugePages_Rsvd: %llu", &minfo->hugepages_rsvd);
		} else if (strncmp(line, "HugePages_Surp:", 15) == 0) {
			sscanf(line, "HugePages_Surp: %llu", &minfo->hugepages_surp);
		} else if (strncmp(line, "Hugepagesize:", 13) == 0) {
			sscanf(line, "Hugepagesize: %llu kB", &minfo->hugepagesize);
		} else if (strncmp(line, "DirectMap4k:", 12) == 0) {
			sscanf(line, "DirectMap4k: %llu kB", &minfo->direct_map_4k);
		} else if (strncmp(line, "DirectMap2M:", 12) == 0) {
			sscanf(line, "DirectMap2M: %llu kB", &minfo->direct_map_2m);
		} else if (strncmp(line, "DirectMap1G:", 12) == 0) {
			sscanf(line, "DirectMap1G: %llu kB", &minfo->direct_map_1g);
		}
	}
	fclose(fp);

	int r = clock_gettime(CLOCK_MONOTONIC, &minfo->readtime);
	if (r) {
		fprintf(stderr, "clock_gettime(3) returned %d, errno %d\n",
			r, errno);
		return r;
	}

	// Write all memory stats with timestamp (split into multiple fprintf calls to avoid compiler warnings)
	// Write timestamp
	fprintf(output_fp_meminfo, "%ld.%09ld", minfo->readtime.tv_sec, minfo->readtime.tv_nsec);
	
	// Write basic memory info (10 fields)
	fprintf(output_fp_meminfo, " %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
		minfo->mem_total, minfo->mem_free, minfo->mem_available, minfo->buffers,
		minfo->cached, minfo->swap_cached, minfo->active, minfo->inactive,
		minfo->active_anon, minfo->inactive_anon);
	
	// Write active/inactive details and memory locks (10 fields)
	fprintf(output_fp_meminfo, " %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
		minfo->active_file, minfo->inactive_file, minfo->unevictable, minfo->mlocked,
		minfo->swap_total, minfo->swap_free, minfo->dirty, minfo->writeback,
		minfo->anon_pages, minfo->mapped);
	
	// Write slab and kernel memory (10 fields)
	fprintf(output_fp_meminfo, " %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
		minfo->shmem, minfo->slab, minfo->s_reclaimable, minfo->s_unreclaim,
		minfo->kernel_stack, minfo->page_tables, minfo->nfs_unstable, minfo->bounce,
		minfo->writeback_tmp, minfo->commit_limit);
	
	// Write vmalloc and special memory (10 fields)
	fprintf(output_fp_meminfo, " %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
		minfo->committed_as, minfo->vmalloc_total, minfo->vmalloc_used, minfo->vmalloc_chunk,
		minfo->hardware_corrupted, minfo->anon_huge_pages, minfo->shmem_huge_pages,
		minfo->shmem_pmd_mapped, minfo->cma_total, minfo->cma_free);
	
	// Write hugepages and direct mapping (7 fields + newline)
	fprintf(output_fp_meminfo, " %llu %llu %llu %llu %llu %llu %llu\n",
		minfo->hugepages_total, minfo->hugepages_free, minfo->hugepages_rsvd,
		minfo->hugepages_surp, minfo->hugepagesize, minfo->direct_map_4k,
		minfo->direct_map_2m, minfo->direct_map_1g);

	return 0;
}

int proc_pid_stats_read_and_write_to_file(struct proc_pid_stats *pstats, int target_pid)
{
	char proc_stat_path[256];
	snprintf(proc_stat_path, sizeof(proc_stat_path), "/proc/%d/stat", target_pid);
	
	FILE *fp;
	if (!(fp = fopen(proc_stat_path, "r"))) {
		fprintf(stderr, "failed to read %s\n", proc_stat_path);
		return -1;
	}
	
	// Read the first 25 fields from /proc/[pid]/stat
	// Note: We use %255s for comm to prevent buffer overflow
	int r = fscanf(fp, "%d %255s %c %d %d %d %d %d %lu %lu %lu %lu %lu %lu %lu %ld %ld %ld %ld %ld %ld %llu %lu %ld %lu",
		       &pstats->pid, pstats->comm, &pstats->state,
		       &pstats->ppid, &pstats->pgrp, &pstats->session,
		       &pstats->tty_nr, &pstats->tpgid, &pstats->flags,
		       &pstats->minflt, &pstats->cminflt, &pstats->majflt,
		       &pstats->cmajflt, &pstats->utime, &pstats->stime,
		       &pstats->cutime, &pstats->cstime, &pstats->priority,
		       &pstats->nice, &pstats->num_threads, &pstats->itrealvalue,
		       &pstats->starttime, &pstats->vsize, &pstats->rss,
		       &pstats->rsslim);
	fclose(fp);

	r = clock_gettime(CLOCK_MONOTONIC, &pstats->readtime);
	if (r) {
		fprintf(stderr, "clock_gettime(3) returned %d, errno %d\n",
			r, errno);
		return r;
	}

	// Write key stats with timestamp (focusing on most useful fields)
	fprintf(output_fp_proc_pid_stats, "%ld.%09ld %d %c %lu %lu %lu %lu %ld %lu %ld %lu\n",
		pstats->readtime.tv_sec, pstats->readtime.tv_nsec,
		pstats->pid, pstats->state, pstats->utime, pstats->stime,
		pstats->minflt, pstats->majflt, pstats->num_threads,
		pstats->vsize, pstats->rss, pstats->flags);

	return 0;
}

void cleanup_and_exit(int sig)
{
	printf("\nReceived signal %d, cleaning up...\n", sig);
	
	if (output_fp_sgx_stats) {
		printf("Flushing SGX stats...\n");
		fflush(output_fp_sgx_stats);
		fclose(output_fp_sgx_stats);
		output_fp_sgx_stats = NULL;
	}
	
	if (output_fp_proc_pid_stats) {
		printf("Flushing proc PID stats...\n");
		fflush(output_fp_proc_pid_stats);
		fclose(output_fp_proc_pid_stats);
		output_fp_proc_pid_stats = NULL;
	}
	
	if (output_fp_meminfo) {
		printf("Flushing meminfo stats...\n");
		fflush(output_fp_meminfo);
		fclose(output_fp_meminfo);
		output_fp_meminfo = NULL;
	}
	
	if (output_fp_proc_pid_io) {
		printf("Flushing proc PID I/O stats...\n");
		fflush(output_fp_proc_pid_io);
		fclose(output_fp_proc_pid_io);
		output_fp_proc_pid_io = NULL;
	}
	
	if (output_fp_diskstats) {
		printf("Flushing disk stats...\n");
		fflush(output_fp_diskstats);
		fclose(output_fp_diskstats);
		output_fp_diskstats = NULL;
	}
	
	printf("Cleanup complete. Exiting.\n");
	exit(EXIT_SUCCESS);
}

void setup_signal_handlers(void)
{
	// Set up signal handlers for graceful shutdown
	signal(SIGINT, cleanup_and_exit);   // Ctrl+C
	signal(SIGTERM, cleanup_and_exit);  // Termination signal
	signal(SIGHUP, cleanup_and_exit);   // Hangup signal
}

void print_usage(const char *program_name)
{
    printf("Usage: %s <pid> <output_directory> <disk_device>\n", program_name);
    printf("  pid: Process ID for monitoring\n");
    printf("  output_directory: Directory to write stats files\n");
    printf("  disk_device: Disk device to monitor (e.g., sdc1)\n");
    printf("\nReads SGX statistics from %s, process stats from /proc/<pid>/stat, process I/O from /proc/<pid>/io, memory info from /proc/meminfo, and disk stats from /proc/diskstats\n", SGX_STATS);
    printf("Writes to:\n");
    printf("  <output_directory>/_sgxstats.log\n");
    printf("  <output_directory>/_procpidstats.log\n");
    printf("  <output_directory>/_procpidio.log\n");
    printf("  <output_directory>/_meminfo.log\n");
    printf("  <output_directory>/_diskstats.log\n");
    printf("Send SIGINT (Ctrl+C), SIGTERM, or SIGHUP to stop gracefully.\n");
}

int main(int argc, char *argv[])
{
	struct stats stats;
	struct proc_pid_stats pstats;
	struct diskstats dstats;
	struct meminfo minfo;
	struct proc_pid_io pio;
	char* output_file_sgx_stats = calloc(1, 256);
	char* output_file_proc_pid_stats = calloc(1, 256);
	char* output_file_diskstats = calloc(1, 256);
	char* output_file_proc_pid_io = calloc(1, 256);
	char* output_file_meminfo = calloc(1, 256);
	
	if (!output_file_sgx_stats || !output_file_proc_pid_stats || !output_file_diskstats || !output_file_proc_pid_io || !output_file_meminfo) {
		fprintf(stderr, "Error: Memory allocation failed\n");
		return EXIT_FAILURE;
	}
	int pid;
	const char *disk_device;

	// Parse command line arguments
	if (argc != 4) {
		fprintf(stderr, "Error: PID, output directory, and disk device are required\n\n");
		print_usage(argv[0]);
		return EXIT_FAILURE;
	}

	pid = atoi(argv[1]);
	disk_device = argv[3];
	
	int rv1 = snprintf(output_file_sgx_stats, 256, "%s%s", argv[2], sgx_stats_file);
	int rv2 = snprintf(output_file_proc_pid_stats, 256, "%s%s", argv[2], proc_pid_stats_file);
	int rv3 = snprintf(output_file_diskstats, 256, "%s%s", argv[2], diskstats_file);
	int rv4 = snprintf(output_file_proc_pid_io, 256, "%s%s", argv[2], proc_pid_io_file);
	int rv5 = snprintf(output_file_meminfo, 256, "%s%s", argv[2], meminfo_file);
	
	if(rv1 < 0 || rv2 < 0 || rv3 < 0 || rv4 < 0 || rv5 < 0) {
		fprintf(stderr, "Error: Failed to create output file paths\n");
		return EXIT_FAILURE;
	}

	// Set up signal handlers for graceful shutdown
	setup_signal_handlers();

	// Open SGX stats output file
	output_fp_sgx_stats = fopen(output_file_sgx_stats, "w");
	if (!output_fp_sgx_stats) {
		fprintf(stderr, "Error: Failed to open SGX stats file %s: %s\n", 
			output_file_sgx_stats, strerror(errno));
		return EXIT_FAILURE;
	}

	// Open proc PID stats output file
	output_fp_proc_pid_stats = fopen(output_file_proc_pid_stats, "w");
	if (!output_fp_proc_pid_stats) {
		fprintf(stderr, "Error: Failed to open proc PID stats file %s: %s\n", 
			output_file_proc_pid_stats, strerror(errno));
		return EXIT_FAILURE;
	}

	// Open meminfo output file
	output_fp_meminfo = fopen(output_file_meminfo, "w");
	if (!output_fp_meminfo) {
		fprintf(stderr, "Error: Failed to open meminfo file %s: %s\n", 
			output_file_meminfo, strerror(errno));
		return EXIT_FAILURE;
	}

	// Open proc PID I/O stats output file
	output_fp_proc_pid_io = fopen(output_file_proc_pid_io, "w");
	if (!output_fp_proc_pid_io) {
		fprintf(stderr, "Error: Failed to open proc PID I/O stats file %s: %s\n", 
			output_file_proc_pid_io, strerror(errno));
		return EXIT_FAILURE;
	}

	// Open disk stats output file
	output_fp_diskstats = fopen(output_file_diskstats, "w");
	if (!output_fp_diskstats) {
		fprintf(stderr, "Error: Failed to open disk stats file %s: %s\n", 
			output_file_diskstats, strerror(errno));
		return EXIT_FAILURE;
	}

	// Write headers to all output files so that others can interpret it
	write_file_headers();

	printf("Starting statistics monitoring...\n");
	printf("Monitoring PID: %d\n", pid);
	printf("Monitoring disk device: %s\n", disk_device);
	printf("Writing SGX stats to: %s\n", output_file_sgx_stats);
	printf("Writing proc PID stats to: %s\n", output_file_proc_pid_stats);
	printf("Writing proc PID I/O stats to: %s\n", output_file_proc_pid_io);
	printf("Writing meminfo stats to: %s\n", output_file_meminfo);
	printf("Writing disk stats to: %s\n", output_file_diskstats);
	printf("Send signal to stop gracefully (Ctrl+C, SIGTERM, etc.)\n\n");

	// Main loop - read and write stats continuously
	while (1) {
		// Read and write SGX statistics
		if (sgx_stats_read_and_write_to_file(&stats) != 0) {
			fprintf(stderr, "Error: Failed to read/write SGX statistics\n");
			cleanup_and_exit(-1);
		}

		// Read and write proc PID statistics
		if (proc_pid_stats_read_and_write_to_file(&pstats, pid) != 0) {
			fprintf(stderr, "Error: Failed to read/write proc PID statistics\n");
			cleanup_and_exit(-1);
		}

		// Read and write memory info statistics
		if (meminfo_read_and_write_to_file(&minfo) != 0) {
			fprintf(stderr, "Error: Failed to read/write meminfo statistics\n");
			cleanup_and_exit(-1);
		}

		// Read and write proc PID I/O statistics
		if (proc_pid_io_read_and_write_to_file(&pio, pid) != 0) {
			fprintf(stderr, "Error: Failed to read/write proc PID I/O statistics\n");
			cleanup_and_exit(-1);
		}

		// Read and write disk statistics
		if (diskstats_read_and_write_to_file(&dstats, disk_device) != 0) {
			fprintf(stderr, "Error: Failed to read/write disk statistics\n");
			cleanup_and_exit(-1);
		}

		// Print status to stdout
		printf("Recorded stats at %ld.%09ld - SGX active enclaves: %u, Process state: %c, threads: %ld, I/O read: %llu MB, Memory free: %llu MB, Disk %s: %lu reads, %lu writes\n",
			stats.readtime.tv_sec, stats.readtime.tv_nsec,
			stats.enclaves_created - stats.enclaves_released,
			pstats.state, pstats.num_threads, pio.read_bytes / (1024*1024),
			minfo.mem_free / 1024, dstats.device_name,
			dstats.reads_completed, dstats.writes_completed);

		// Sleep for 1 second before next reading
		sleep(1);
	}

	return EXIT_SUCCESS;
}
