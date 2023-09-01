
snic_sources = [
  'snic.c',
  'snic_common.c',
  'snic_conf.c',
  'snic_heartbeat.c',
  'snic_event.c',
  'snic_bf2.c',
  'jsonrpc_client.c',
  'snic_agent.c',
  'snic_vdpa.c',
  'virsnicdevobjlist.c',
  'snic_recovery.c',
]

snic_lib = static_library(
  'snic_agent',
  snic_sources,
  dependencies: [
    src_dep,
  ],
  include_directories: [
    conf_inc_dir,
    hypervisor_inc_dir,
  ],
)

libvirt_libs += snic_lib
