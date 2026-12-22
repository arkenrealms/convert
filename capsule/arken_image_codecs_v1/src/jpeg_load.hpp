#pragma once
// Included after a translation unit's private stb_image implementation: the same
// 8-bit JPEG load as stbi_load_from_memory(..., 4), with an inverse DCT that is
// defined for every input. stb's own kernel overflows `int` when a corrupt stream
// yields extreme coefficients; this one wraps, and is identical where stb's does not.
#include <memory>

namespace {
struct JpegIdct {
    unsigned x0,x1,x2,x3,t0,t1,t2,t3;
    static constexpr unsigned Fixed(double value){return static_cast<unsigned>(static_cast<int>(value*4096+0.5));}
    JpegIdct(int s0,int s1,int s2,int s3,int s4,int s5,int s6,int s7){
        const unsigned a=unsigned(s2),b=unsigned(s6),even=(a+b)*Fixed(0.5411961f);
        const unsigned e2=even+b*Fixed(-1.847759065f),e3=even+a*Fixed(0.765366865f);
        const unsigned e0=(unsigned(s0)+unsigned(s4))*4096u,e1=(unsigned(s0)-unsigned(s4))*4096u;
        x0=e0+e3;x3=e0-e3;x1=e1+e2;x2=e1-e2;
        t0=unsigned(s7);t1=unsigned(s5);t2=unsigned(s3);t3=unsigned(s1);
        unsigned p3=t0+t2,p4=t1+t3,p1=t0+t3,p2=t1+t2;
        const unsigned p5=(p3+p4)*Fixed(1.175875602f);
        t0*=Fixed(0.298631336f);t1*=Fixed(2.053119869f);t2*=Fixed(3.072711026f);t3*=Fixed(1.501321110f);
        p1=p5+p1*Fixed(-0.899976223f);p2=p5+p2*Fixed(-2.562915447f);
        p3*=Fixed(-1.961570560f);p4*=Fixed(-0.390180644f);
        t3+=p1+p4;t2+=p2+p3;t1+=p2+p4;t0+=p1+p3;
    }
    void round(unsigned bias){x0+=bias;x1+=bias;x2+=bias;x3+=bias;}
};
void jpeg_idct_block(stbi_uc* out,int stride,short data[64]){
    int value[64];
    for(int i=0;i<8;++i){
        const short* d=data+i;int* v=value+i;
        if(!d[8]&&!d[16]&&!d[24]&&!d[32]&&!d[40]&&!d[48]&&!d[56]){
            for(int k=0;k<64;k+=8)v[k]=d[0]*4;
            continue;
        }
        JpegIdct k(d[0],d[8],d[16],d[24],d[32],d[40],d[48],d[56]);
        k.round(512);
        v[0]=int(k.x0+k.t3)>>10;v[56]=int(k.x0-k.t3)>>10;v[8]=int(k.x1+k.t2)>>10;v[48]=int(k.x1-k.t2)>>10;
        v[16]=int(k.x2+k.t1)>>10;v[40]=int(k.x2-k.t1)>>10;v[24]=int(k.x3+k.t0)>>10;v[32]=int(k.x3-k.t0)>>10;
    }
    for(int i=0;i<8;++i,out+=stride){
        const int* v=value+i*8;
        JpegIdct k(v[0],v[1],v[2],v[3],v[4],v[5],v[6],v[7]);
        k.round(65536+(128u<<17));
        out[0]=stbi__clamp(int(k.x0+k.t3)>>17);out[7]=stbi__clamp(int(k.x0-k.t3)>>17);
        out[1]=stbi__clamp(int(k.x1+k.t2)>>17);out[6]=stbi__clamp(int(k.x1-k.t2)>>17);
        out[2]=stbi__clamp(int(k.x2+k.t1)>>17);out[5]=stbi__clamp(int(k.x2-k.t1)>>17);
        out[3]=stbi__clamp(int(k.x3+k.t0)>>17);out[4]=stbi__clamp(int(k.x3-k.t0)>>17);
    }
}
// The result is released with stbi_image_free.
stbi_uc* load_jpeg_rgba(const stbi_uc* data,int size,int* width,int* height,int* components){
    stbi__context context;
    stbi__start_mem(&context,data,size);
    auto decoder=std::make_unique<stbi__jpeg>();
    decoder->s=&context;
    stbi__setup_jpeg(decoder.get());
    decoder->idct_block_kernel=jpeg_idct_block;
    return load_jpeg_image(decoder.get(),width,height,components,4);
}
}
