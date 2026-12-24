#include "gpu_texture.h"

namespace sf = sameframe;

sf::Result createTexture(sf::Device& device, const sf::TextureDesc& desc, GpuTexture* out) {
    const sf::Result result = device.createTexture(desc, &out->texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = out->texture;
    view.kind = desc.kind;
    return device.createTextureView(view, &out->view);
}

sf::Result createDepth(sf::Device& device, const char* name, uint32_t width, uint32_t height,
                       GpuTexture* out, sf::TextureUsage extraUsage) {
    sf::TextureDesc desc;
    desc.name = name;
    desc.format = sf::Format::Depth32Float;
    desc.size = {width, height, 1};
    desc.usage = sf::TextureUsage::RenderTarget | extraUsage;
    return createTexture(device, desc, out);
}

void destroy(sf::Device& device, GpuTexture& texture) {
    device.destroy(texture.view);
    device.destroy(texture.texture);
    texture = {};
}
