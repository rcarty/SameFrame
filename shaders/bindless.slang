// import this before using a .Handle, so its bindings match the Vulkan backend
#if BINDLESS
export T getDescriptorFromHandle<T>(DescriptorHandle<T> handle) where T : IOpaqueDescriptor
{
    return defaultGetDescriptorFromHandle(handle, BindlessDescriptorOptions.None);
}
#endif
