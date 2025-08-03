all:
	gcc test_spmc_dequeue.c mpmc.c spmc.c -pthread -o test_spmc_dequeue
	gcc test_mpmc_dequeue.c mpmc.c spmc.c -pthread -o test_mpmc_dequeue
	gcc test_spmc_overcommit.c mpmc.c spmc.c -pthread -o test_spmc_overcommit

clean:
	rm -f test_mpmc_dequeue
	rm -f test_spmc_dequeue
