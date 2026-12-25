/* What phone_elements.c wants of Wine, for its test. */
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

#include <gst/gst.h>

#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

extern GstElement *create_element(const char *name, const char *plugin_set);
extern GstElementFactory *phone_factory(GstElementFactory *factory);
extern GstElement *create_video_converter(void);
