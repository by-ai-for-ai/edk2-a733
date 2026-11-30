// Minimal X11 (xcb) Vulkan swapchain probe: prints the VkResult of every step.
#define VK_USE_PLATFORM_XCB_KHR
#include <vulkan/vulkan.h>
#include <xcb/xcb.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#define CK(x) do{VkResult r_=(x);printf("%-44s -> %d\n",#x,r_);if(r_<0)exit(1);}while(0)
int main(void){
  xcb_connection_t*c=xcb_connect(NULL,NULL); xcb_screen_t*s=xcb_setup_roots_iterator(xcb_get_setup(c)).data;
  xcb_window_t w=xcb_generate_id(c); xcb_create_window(c,XCB_COPY_FROM_PARENT,w,s->root,0,0,320,240,0,XCB_WINDOW_CLASS_INPUT_OUTPUT,s->root_visual,0,NULL); xcb_map_window(c,w); xcb_flush(c);
  const char*ie[]={"VK_KHR_surface","VK_KHR_xcb_surface"}; VkInstanceCreateInfo ici={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.enabledExtensionCount=2,.ppEnabledExtensionNames=ie};
  VkInstance in; CK(vkCreateInstance(&ici,NULL,&in));
  VkXcbSurfaceCreateInfoKHR sci={.sType=VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR,.connection=c,.window=w}; VkSurfaceKHR sf; CK(vkCreateXcbSurfaceKHR(in,&sci,NULL,&sf));
  uint32_t n=1; VkPhysicalDevice pd; CK(vkEnumeratePhysicalDevices(in,&n,&pd));
  VkBool32 sup=0; CK(vkGetPhysicalDeviceSurfaceSupportKHR(pd,0,sf,&sup)); printf("  surface support = %u\n",sup);
  VkSurfaceCapabilitiesKHR cap; CK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd,sf,&cap)); printf("  minImages=%u maxImages=%u usage=0x%x extent=%ux%u\n",cap.minImageCount,cap.maxImageCount,cap.supportedUsageFlags,cap.currentExtent.width,cap.currentExtent.height);
  uint32_t nf=8; VkSurfaceFormatKHR f[8]; CK(vkGetPhysicalDeviceSurfaceFormatsKHR(pd,sf,&nf,f)); for(uint32_t i=0;i<nf;i++) printf("  format %d cs %d\n",f[i].format,f[i].colorSpace);
  float p=1; VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&p};
  const char*de[]={"VK_KHR_swapchain"}; VkDeviceCreateInfo dci={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&q,.enabledExtensionCount=1,.ppEnabledExtensionNames=de};
  VkDevice d; CK(vkCreateDevice(pd,&dci,NULL,&d));
  VkSwapchainCreateInfoKHR sw={.sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,.surface=sf,.minImageCount=cap.minImageCount,.imageFormat=f[0].format,.imageColorSpace=f[0].colorSpace,.imageExtent=cap.currentExtent,.imageArrayLayers=1,.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,.preTransform=cap.currentTransform,.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,.presentMode=VK_PRESENT_MODE_FIFO_KHR,.clipped=1};
  VkSwapchainKHR sc; CK(vkCreateSwapchainKHR(d,&sw,NULL,&sc));
  printf("SWAPCHAIN OK\n");
  uint32_t ni=8; VkImage im[8]; CK(vkGetSwapchainImagesKHR(d,sc,&ni,im)); printf("  %u images\n",ni);
  VkQueue qu; vkGetDeviceQueue(d,0,0,&qu);
  VkCommandPoolCreateInfo pci={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}; VkCommandPool cp; CK(vkCreateCommandPool(d,&pci,NULL,&cp));
  VkCommandBufferAllocateInfo cai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=cp,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1}; VkCommandBuffer cb; CK(vkAllocateCommandBuffers(d,&cai,&cb));
  VkSemaphoreCreateInfo smi={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VkSemaphore acq,ren; vkCreateSemaphore(d,&smi,NULL,&acq); vkCreateSemaphore(d,&smi,NULL,&ren);
  VkFenceCreateInfo fci={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fe; vkCreateFence(d,&fci,NULL,&fe);
  struct timespec t0,t1; clock_gettime(CLOCK_MONOTONIC,&t0); int frames=0; double el=0;
  while(el<5.0){
    uint32_t idx; VkResult r=vkAcquireNextImageKHR(d,sc,UINT64_MAX,acq,VK_NULL_HANDLE,&idx); if(r<0){printf("acquire -> %d\n",r);break;}
    vkResetCommandBuffer(cb,0); VkCommandBufferBeginInfo bi={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cb,&bi);
    VkImageSubresourceRange rg={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkImageMemoryBarrier b1={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=im[idx],.subresourceRange=rg};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&b1);
    float h=el; VkClearColorValue col={{0.5f+0.5f*sinf(h*2),0.5f+0.5f*sinf(h*2+2.1f),0.5f+0.5f*sinf(h*2+4.2f),1}};
    vkCmdClearColorImage(cb,im[idx],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&col,1,&rg);
    VkImageMemoryBarrier b2=b1; b2.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask=0; b2.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,NULL,0,NULL,1,&b2);
    vkEndCommandBuffer(cb);
    VkPipelineStageFlags ws=VK_PIPELINE_STAGE_TRANSFER_BIT; VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.waitSemaphoreCount=1,.pWaitSemaphores=&acq,.pWaitDstStageMask=&ws,.commandBufferCount=1,.pCommandBuffers=&cb,.signalSemaphoreCount=1,.pSignalSemaphores=&ren};
    r=vkQueueSubmit(qu,1,&si,fe); if(r<0){printf("submit -> %d\n",r);break;}
    VkPresentInfoKHR pi={.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,.waitSemaphoreCount=1,.pWaitSemaphores=&ren,.swapchainCount=1,.pSwapchains=&sc,.pImageIndices=&idx};
    r=vkQueuePresentKHR(qu,&pi); if(r<0){printf("present -> %d\n",r);break;}
    vkWaitForFences(d,1,&fe,1,UINT64_MAX); vkResetFences(d,1,&fe);
    frames++; clock_gettime(CLOCK_MONOTONIC,&t1); el=(t1.tv_sec-t0.tv_sec)+(t1.tv_nsec-t0.tv_nsec)/1e9; }
  printf("PRESENTED %d frames in %.2f s = %.1f fps\n",frames,el,frames/el); return 0; }
