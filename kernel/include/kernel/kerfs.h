#pragma once
#include <stdint.h>
#include <kernel/fsent.h>

int kerfs_init(uint32_t start_lba);
int kerfs_resolve(const char *path, uint32_t *inode_out);
int kerfs_read_file(const char *path, void *buf,uint32_t max_len, uint32_t *out_len);
int kerfs_list(const char *path, fs_entry_t *out, uint32_t max);
int kerfs_stat(const char *path, uint32_t *type, uint32_t *size);
int kerfs_ls(const char *path);
int kerfs_cat(const char *path);
int kerfs_create_file(const char *path);
int kerfs_mkdir(const char *path);
int kerfs_unlink(const char *path);
int kerfs_rmdir(const char *path);
int kerfs_rename(const char *from, const char *to);
int kerfs_write_file(const char *path, const void *buf, uint32_t len);
int kerfs_sync(void);
int kerfs_filesize(const char *path, uint32_t *size);
int kerfs_mount(uint32_t dev, uint32_t start_lba);
int kerfs_probe(uint32_t start_lba);
int kerfs_device(void);