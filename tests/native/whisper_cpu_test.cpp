#include <ggml.h>
#include <ggml-cpu.h>
#include <algorithm>
#include <array>
#include <iostream>
#include <memory>

// Exercise the exact linked CPU backend with synthetic arithmetic. This does
// not create a Whisper context, read weights, or perform transcription.
int main() {
    const std::unique_ptr<ggml_context,decltype(&ggml_free)> context(
        ggml_init({16U*1024U*1024U,nullptr,false}),ggml_free);
    if(!context)return 1;
    auto* a=ggml_new_tensor_2d(context.get(),GGML_TYPE_F32,2,2);
    auto* b=ggml_new_tensor_2d(context.get(),GGML_TYPE_F32,2,2);
    const std::array<float,4> left{2,3,5,7},right{11,13,17,19},expected{61,146,91,218};
    std::copy(left.begin(),left.end(),static_cast<float*>(a->data));
    std::copy(right.begin(),right.end(),static_cast<float*>(b->data));
    auto* product=ggml_mul_mat(context.get(),a,b);
    auto* graph=ggml_new_graph(context.get());
    ggml_build_forward_expand(graph,product);
    if(ggml_graph_compute_with_ctx(context.get(),graph,2)!=GGML_STATUS_SUCCESS)return 2;
    const auto* output=static_cast<const float*>(product->data);
    if(!std::equal(expected.begin(),expected.end(),output))return 3;
    std::cout<<"PASS pinned CPU backend synthetic matrix arithmetic; no model context or weights\n";
}
