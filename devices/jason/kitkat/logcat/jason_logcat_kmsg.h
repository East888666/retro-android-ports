/* Included inside namespace android, after processBuffer(). */
static int readJasonKmsg(log_device_t* devices, bool clear, bool size)
{
    if (clear || size || g_printBinary || g_tail_lines < 0) {
        fprintf(stderr, "jason kmsg: -c, -g, -B and negative -t are unsupported; ring unchanged\n");
        return EXIT_FAILURE;
    }
    for (log_device_t* dev = devices; dev; dev = dev->next) {
        if (strcmp(dev->device, "/dev/log/main") &&
            strcmp(dev->device, "/dev/log/system") &&
            strcmp(dev->device, "/dev/log/radio")) {
            fprintf(stderr, "jason kmsg: unsupported buffer %s (events were not recorded)\n",
                    dev->device);
            return EXIT_FAILURE;
        }
    }
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("jason kmsg: open /dev/kmsg (root read access required)");
        return EXIT_FAILURE;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        perror("jason kmsg: seek oldest record");
        close(fd);
        return EXIT_FAILURE;
    }
    struct timespec wall, mono;
    if (clock_gettime(CLOCK_REALTIME, &wall) || clock_gettime(CLOCK_MONOTONIC, &mono)) {
        perror("jason kmsg: clock_gettime");
        close(fd);
        return EXIT_FAILURE;
    }
    int64_t offset = (int64_t(wall.tv_sec) - int64_t(mono.tv_sec)) * 1000000 +
                     (wall.tv_nsec - mono.tv_nsec) / 1000;
    fprintf(stderr, "jason kmsg: merged main/system/radio text, read once; "
            "wall time estimated, TID unavailable (0), V/D shown as D; "
            "binary events unavailable; root reader only\n");
    log_device_t merged(const_cast<char*>("/dev/kmsg"), false, 'm');
    queued_entry_t* head = NULL;
    queued_entry_t* tail = NULL;
    size_t count = 0;
    int result = EXIT_SUCCESS;
    for (;;) {
        // printk records are normally <=1 KiB; leave room for escaping.
        char raw[8193];
        ssize_t len = read(fd, raw, sizeof(raw) - 1);
        if (len < 0) {
            if (errno == EINTR) continue;
            if (errno == EPIPE) {
                fprintf(stderr, "jason kmsg: ring overrun; records were lost\n");
                continue;
            }
            if (errno == EAGAIN) {
                if (g_nonblock) break;
                struct pollfd pfd = { fd, POLLIN, 0 };
                int ready;
                do { ready = poll(&pfd, 1, -1); } while (ready < 0 && errno == EINTR);
                // kmsg signals POLLERR for overrun; read then reports EPIPE
                // and advances this reader. Do not treat it as a fatal poll.
                if (ready < 0 || (pfd.revents & (POLLHUP | POLLNVAL))) {
                    fprintf(stderr, "jason kmsg: poll failed, revents=0x%x\n", pfd.revents);
                    result = EXIT_FAILURE;
                    break;
                }
                continue;
            }
            perror("jason kmsg: read");
            result = EXIT_FAILURE;
            break;
        }
        if (len == 0) break;
        jason_kmsg::Record record;
        if (!jason_kmsg::parse(raw, static_cast<size_t>(len), &record)) continue;
        // Reject overflow/Y2038, never silently wrap KitKat's int32 time ABI.
        int64_t stamp = static_cast<int64_t>(record.usec);
        if ((offset > 0 && stamp > 0x7fffffffffffffffLL - offset) ||
            (offset < 0 && stamp < -offset)) continue;
        stamp += offset;
        if (stamp < 0 || stamp / 1000000 > jason_kmsg::kInt32Max) continue;
        size_t tagLen = strlen(record.tag);
        size_t msgLen = strlen(record.message);
        size_t payload = 1 + tagLen + 1 + msgLen + 1;
        if (payload > LOGGER_ENTRY_MAX_PAYLOAD) {
            fprintf(stderr, "jason kmsg: oversized Android record skipped\n");
            continue;
        }
        queued_entry_t* item = new queued_entry_t;
        memset(&item->entry, 0, sizeof(item->entry));
        item->entry.len = static_cast<uint16_t>(payload);
        item->entry.pid = record.pid;
        item->entry.tid = 0;
        item->entry.sec = static_cast<int32_t>(stamp / 1000000);
        item->entry.nsec = static_cast<int32_t>((stamp % 1000000) * 1000);
        char* data = item->entry.msg;
        data[0] = static_cast<char>(record.priority);
        memcpy(data + 1, record.tag, tagLen + 1);
        memcpy(data + 2 + tagLen, record.message, msgLen + 1);
        if (!g_tail_lines) {
            processBuffer(&merged, &item->entry);
            delete item;
        } else {
            if (tail) tail->next = item;
            else head = item;
            tail = item;
            if (++count > static_cast<size_t>(g_tail_lines)) {
                queued_entry_t* old = head;
                head = head->next;
                delete old;
                --count;
            }
        }
    }
    while (head) {
        queued_entry_t* item = head;
        head = head->next;
        processBuffer(&merged, &item->entry);
        delete item;
    }
    close(fd);
    return result;
}
