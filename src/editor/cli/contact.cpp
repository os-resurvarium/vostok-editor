#include "cli/cli.h"
#include "render/capture.h"
#include "render/models.h"
#include "render/renderer.h"
#include "render/scene.h"

// --contact <list.txt> <out.bmp> [--cols 8] [--tile 192]: labelled thumbnails of the listed models.
int cli_contact(Vfs& vfs, Renderer& renderer, const CliArgs& args) {
    auto& out = args.out;
    auto& contactList = args.contactList;
    auto& contactCols = args.contactCols;
    auto& contactTile = args.contactTile;
    auto& vfsOk = args.vfsOk;
    std::vector<std::string> names;
    std::string all;
    if (FILE* file = _wfopen(contactList.c_str(), L"rb")) {
        char buffer[4096];
        size_t bytesRead;
        while ((bytesRead = fread(buffer, 1, sizeof buffer, file)) > 0)
            all.append(buffer, bytesRead);
        fclose(file);
    }
    size_t lineStart = 0, lineEnd;
    while (lineStart < all.size()) {
        lineEnd = all.find('\n', lineStart);
        if (lineEnd == std::string::npos)
            lineEnd = all.size();
        std::string line = all.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (!line.empty())
            names.push_back(line);
    }
    if (!vfsOk || names.empty())
        return 2;
    UINT cols = (UINT)std::max(1, contactCols), tile = (UINT)std::max(32, contactTile) & ~3u,
         rows = (UINT)((names.size() + cols - 1) / cols);
    UINT width = cols * tile, height = rows * tile;
    D3D11_TEXTURE2D_DESC textureDesc{
        width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET,
        0,     0};
    ID3D11Texture2D *renderTarget = nullptr, *depthTexture = nullptr;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &renderTarget);
    D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    ID3D11RenderTargetView *rtv = nullptr, *urtv = nullptr;
    renderer.dev->CreateRenderTargetView(renderTarget, &viewDesc, &rtv);
    viewDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    renderer.dev->CreateRenderTargetView(renderTarget, &viewDesc, &urtv);
    textureDesc.Format = DXGI_FORMAT_D32_FLOAT;
    textureDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &depthTexture);
    ID3D11DepthStencilView* dsv = nullptr;
    renderer.dev->CreateDepthStencilView(depthTexture, nullptr, &dsv);
    float bg[4] = {0.025f, 0.028f, 0.035f, 1};
    renderer.ctx->ClearRenderTargetView(rtv, bg);
    std::vector<int> drawn(names.size(), 0);
    for (size_t index = 0; index < names.size(); index++) {
        Model* thumbModel = model(vfs, renderer, names[index]);
        if (thumbModel->surfaces.empty())
            continue;
        render_model_into(renderer, *thumbModel, 1.2f, rtv, dsv, (float)(index % cols * tile),
                          (float)(index / cols * tile), (float)tile, false);
        drawn[index] = 1;
    }
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplWin32_Init(renderer.window);
    ImGui_ImplDX11_Init(renderer.dev, renderer.ctx);
    for (int frame = 0; frame < 2; frame++) {
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::GetIO().DisplaySize = ImVec2((float)width, (float)height);
        ImGui::NewFrame();
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        for (size_t index = 0; index < names.size(); index++) {
            float tileX = (float)(index % cols * tile), tileY = (float)(index / cols * tile);
            std::string label =
                std::to_string(index) + " " +
                names[index].substr(names[index].rfind('/') == std::string::npos ? 0 : names[index].rfind('/') + 1);
            if (!drawn[index])
                label += " (no mesh)";
            drawList->AddRectFilled({tileX, tileY}, {tileX + tile, tileY + 16}, IM_COL32(0, 0, 0, 170));
            drawList->PushClipRect({tileX, tileY}, {tileX + tile - 2, tileY + tile});
            drawList->AddText({tileX + 3, tileY + 1}, IM_COL32(255, 230, 150, 255), label.c_str());
            drawList->PopClipRect();
            drawList->AddRect({tileX, tileY}, {tileX + tile, tileY + tile}, IM_COL32(60, 60, 70, 255));
        }
        ImGui::Render();
    }
    renderer.ctx->OMSetRenderTargets(1, &urtv, nullptr);
    D3D11_VIEWPORT viewport{0, 0, (float)width, (float)height, 0, 1};
    renderer.ctx->RSSetViewports(1, &viewport);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    write_bmp(renderer, out, renderTarget, width, height);
    return 0;
}
