scp -r /disk/yyl/yyl_work/MCE-ASW/tsp_comm/sdk-aarch64-linux-gnu/site-packages  root@172.16.4.7:/usr/lib/python3.11/site-packages

scp -r ~/yyl_work/J6M_SDK/D4L_build_202509252140_9581b48d/minieye_sdk/lib/libminieye_sysinfo.so  root@172.16.4.7:/middleware/lib

~/yyl_work/MCE-ASW/tsp_comm/sdk-aarch64-linux-gnu/bin/7zz
~/yyl_work/MCE-ASW/tsp_comm/sdk-aarch64-linux-gnu/bin/7zzs


scp  -J 1.94.137.137 -P 5098 -r  ~/yyl_work/J6M_SDK/D4L_build_202509252140_9581b48d/minieye_sdk/lib/libminieye_sysinfo.so    root@localhost:/middleware/lib

scp  -J 1.94.137.137 -P 5098 -r /disk/yyl/yyl_work/MCE-ASW/tsp_comm/sdk-aarch64-linux-gnu/site-packages  root@localhost:/usr/lib/python3.11/site-packages

scp -J  root@1.94.137.137 -P 5008 ./libmap_config_downloader.so ./test_downloader   root@localhost:/map/baidu_ldmap/yyl

scp -J root@1.94.137.137 -P 5008 ./libmap_config_downloader.so ./test_downloader   root@localhost:/map/baidu_ldmap/yyl

export PYTHONPATH=/usr/lib/python3.11:/usr/lib/python3.11/site-packages
