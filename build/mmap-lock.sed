s/down_read\(&(([a-z_]+(->|\.))*[a-z_]+)->mmap_sem\)/mmap_read_lock(\1)/g
s/up_read\(&(([a-z_]+(->|\.))*[a-z_]+)->mmap_sem\)/mmap_read_unlock(\1)/g
s/down_write\(&(([a-z_]+(->|\.))*[a-z_]+)->mmap_sem\)/mmap_write_lock(\1)/g
s/up_write\(&(([a-z_]+(->|\.))*[a-z_]+)->mmap_sem\)/mmap_write_unlock(\1)/g
