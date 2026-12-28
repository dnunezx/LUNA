#ifndef _FORWARDER_H_
#define _FORWARDER_H_


// Forward an image to its selected PS2 core without loading the UI.
int forwardBoot(const char *bootPath, const char **problem);

#endif
