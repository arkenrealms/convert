#include "tiff.hpp"
#include "tiff_directory.hpp"
#include <array>

// ITU-T T.4 (Modified Huffman, Group 3 one- and two-dimensional) and T.6
// (Group 4) for TIFF compressions 2, 3 and 4. Output is the TIFF raw bilevel
// layout: MSB first, white runs 0 and black runs 1, each row starting on a byte.
// Work is linear in the encoded bits plus the output extent: every code read
// consumes at least one bit and every row is written once. A row that does not
// end exactly at the image width rejects the chunk; there are no partial rows.
namespace arken::image::v1::detail {
namespace {
// Index = run length for the terminating codes, 64*(index+1) for make-up codes.
constexpr const char* white_terminating[64]={
    "00110101","000111","0111","1000","1011","1100","1110","1111","10011","10100","00111","01000","001000","000011","110100","110101",
    "101010","101011","0100111","0001100","0001000","0010111","0000011","0000100","0101000","0101011","0010011","0100100","0011000",
    "00000010","00000011","00011010","00011011","00010010","00010011","00010100","00010101","00010110","00010111","00101000","00101001",
    "00101010","00101011","00101100","00101101","00000100","00000101","00001010","00001011","01010010","01010011","01010100","01010101",
    "00100100","00100101","01011000","01011001","01011010","01011011","01001010","01001011","00110010","00110011","00110100"};
constexpr const char* white_makeup[27]={
    "11011","10010","010111","0110111","00110110","00110111","01100100","01100101","01101000","01100111","011001100","011001101",
    "011010010","011010011","011010100","011010101","011010110","011010111","011011000","011011001","011011010","011011011","010011000",
    "010011001","010011010","011000","010011011"};
constexpr const char* black_terminating[64]={
    "0000110111","010","11","10","011","0011","0010","00011","000101","000100","0000100","0000101","0000111","00000100","00000111",
    "000011000","0000010111","0000011000","0000001000","00001100111","00001101000","00001101100","00000110111","00000101000",
    "00000010111","00000011000","000011001010","000011001011","000011001100","000011001101","000001101000","000001101001",
    "000001101010","000001101011","000011010010","000011010011","000011010100","000011010101","000011010110","000011010111",
    "000001101100","000001101101","000011011010","000011011011","000001010100","000001010101","000001010110","000001010111",
    "000001100100","000001100101","000001010010","000001010011","000000100100","000000110111","000000111000","000000100111",
    "000000101000","000001011000","000001011001","000000101011","000000101100","000001011010","000001100110","000001100111"};
constexpr const char* black_makeup[27]={
    "0000001111","000011001000","000011001001","000001011011","000000110011","000000110100","000000110101","0000001101100",
    "0000001101101","0000001001010","0000001001011","0000001001100","0000001001101","0000001110010","0000001110011","0000001110100",
    "0000001110101","0000001110110","0000001110111","0000001010010","0000001010011","0000001010100","0000001010101","0000001011010",
    "0000001011011","0000001100100","0000001100101"};
// 1792..2560 in steps of 64, shared by both colours.
constexpr const char* extended_makeup[13]={
    "00000001000","00000001100","00000001101","000000010010","000000010011","000000010100","000000010101","000000010110",
    "000000010111","000000011100","000000011101","000000011110","000000011111"};
constexpr unsigned lookup_bits=13;
struct RunCode {std::uint16_t run=0;std::uint8_t length=0;};
struct RunTable {
    std::array<RunCode,1u<<lookup_bits> codes{};
    bool prefix_free=true;
    constexpr void add(const char* text,unsigned run){
        unsigned value=0,length=0;
        for(;text[length];++length)value=(value<<1)|unsigned(text[length]=='1');
        const unsigned free=lookup_bits-length;
        for(unsigned i=0;i<(1u<<free);++i){
            auto& code=codes[(value<<free)|i];
            if(code.length)prefix_free=false;
            code={std::uint16_t(run),std::uint8_t(length)};
        }
    }
};
constexpr RunTable make_table(const char* const (&terminating)[64],const char* const (&makeup)[27]){
    RunTable table;
    for(unsigned i=0;i<64;++i)table.add(terminating[i],i);
    for(unsigned i=0;i<27;++i)table.add(makeup[i],64*(i+1));
    for(unsigned i=0;i<13;++i)table.add(extended_makeup[i],1792+64*i);
    return table;
}
constexpr RunTable white_table=make_table(white_terminating,white_makeup);
constexpr RunTable black_table=make_table(black_terminating,black_makeup);
static_assert(white_table.prefix_free&&black_table.prefix_free);

struct BitReader {
    Bytes bytes;
    std::uint64_t position=0;
    std::uint64_t size()const {return std::uint64_t(bytes.size())*8;}
    std::uint64_t left()const {return size()-position;}
    // Next `count` (at most 16) bits, zero padded past the end.
    unsigned peek(unsigned count)const {
        const auto byte=std::size_t(position/8);std::uint32_t window=0;
        for(std::size_t i=0;i<3;++i)window=(window<<8)|(byte+i<bytes.size()?U8(bytes,byte+i):0u);
        return (window>>(24-unsigned(position%8)-count))&((1u<<count)-1u);
    }
    void skip(unsigned count){TiffRequire(count<=left(),DecodeError::truncated);position+=count;}
    void align(){position=std::min(size(),(position+7)/8*8);}
};
// One complete run: any make-up codes, then exactly one terminating code.
std::uint32_t read_run(BitReader& bits,bool black,std::uint32_t limit){
    const auto& table=black?black_table:white_table;
    std::uint32_t run=0;
    for(;;){
        const auto code=table.codes[bits.peek(lookup_bits)];
        TiffRequire(code.length!=0,bits.left()<lookup_bits?DecodeError::truncated:DecodeError::invalid_run);
        bits.skip(code.length);
        TiffRequire(code.run<=limit-run,DecodeError::invalid_run);
        run+=code.run;
        if(code.run<64)return run;
    }
}
// Changing elements of one row in coding order, never decreasing: even entries
// turn black, odd entries turn white. Zero-length runs keep their two equal
// entries: real encoders write them and then code the next row against them (a
// pass over nothing), and libtiff reads them the same way. Honest rows have at
// most width+1 changes; the cap keeps zero-length runs from growing the row with
// the input instead of with the image.
struct Row {
    std::vector<std::uint32_t> changes;
    std::size_t limit;
    explicit Row(std::uint32_t width):limit(2*std::size_t(width)+16) {}
    void add(std::uint32_t at){
        TiffRequire(changes.size()<limit,DecodeError::invalid_run);
        changes.push_back(at);
    }
};
void read_row_1d(BitReader& bits,std::uint32_t width,Row& row){
    std::uint32_t at=0;bool black=false;
    while(at<width){
        at+=read_run(bits,black,width-at);
        if(at<width)row.add(at);
        black=!black;
    }
}
void read_row_2d(BitReader& bits,std::uint32_t width,const Row& reference,Row& row){
    const auto& r=reference.changes;
    const auto position=[&](std::size_t i){return i<r.size()?r[i]:width;};
    std::uint32_t a0=0;bool black=false;std::size_t next=0;
    while(a0<width){
        // b1: first change right of a0 whose colour is opposite to a0's. The
        // index parity is the colour; `next` only ever steps back by one. Before
        // the first run a0 is an imaginary element left of the row, so a change
        // at position 0 still counts.
        if(!row.changes.empty())while(next<r.size()&&r[next]<=a0)next+=2;
        const auto b1=position(next);
        int offset=0;
        const auto code=bits.peek(7);
        if(code&0x40){bits.skip(1);}
        else if(code&0x20){bits.skip(3);offset=code&0x10?1:-1;}
        else if(code&0x10){ // Horizontal: 001 and two runs.
            bits.skip(3);
            const auto first=read_run(bits,black,width-a0);
            const auto a1=a0+first;
            const auto a2=a1+read_run(bits,!black,width-a1);
            if(a1<width)row.add(a1);
            if(a2<width)row.add(a2);
            a0=a2;continue;
        }else if(code&0x08){ // Pass: 0001.
            bits.skip(4);
            const auto b2=position(next+1);
            TiffRequire(b2<width,DecodeError::invalid_run);
            a0=b2;next+=2;continue;
        }else if(code&0x04){bits.skip(6);offset=code&0x02?2:-2;}
        else if(code&0x02){bits.skip(7);offset=code&0x01?3:-3;}
        else{
            TiffRequire(bits.left()>=7,DecodeError::truncated);
            // 0000001xxx introduces an extension (111: uncompressed mode); an
            // EOFB or EOL here means that rows are missing.
            throw code==1?DecodeError::unsupported_compression:bits.peek(12)==1?DecodeError::truncated:DecodeError::invalid_run;
        }
        const auto a1=std::int64_t(b1)+offset;
        TiffRequire(a1>=std::int64_t(a0)&&a1<=std::int64_t(width),DecodeError::invalid_run);
        a0=std::uint32_t(a1);
        if(a0<width)row.add(a0);
        black=!black;
        next=next?next-1:1;
    }
}
void paint(const Row& row,std::uint32_t width,std::span<std::byte> output){
    for(std::size_t i=0;i<row.changes.size();i+=2){
        const std::size_t begin=row.changes[i],end=i+1<row.changes.size()?row.changes[i+1]:width;
        if(begin==end)continue;
        const auto first=begin/8,last=(end-1)/8;
        const unsigned head=0xffu>>(begin%8),tail=(0xff00u>>((end-1)%8+1))&0xffu;
        if(first==last){output[first]|=std::byte(head&tail);continue;}
        output[first]|=std::byte(head);
        std::fill(output.begin()+std::ptrdiff_t(first+1),output.begin()+std::ptrdiff_t(last),std::byte{0xff});
        output[last]|=std::byte(tail);
    }
}
// Group 3 row prefix: optional zero fill and an EOL (eleven or more zeros and a
// one; no run code starts with more than seven zeros). Returns whether an EOL
// was present. EOL byte alignment (T4Options bit 2) is just such fill.
bool read_eol(BitReader& bits){
    if(bits.peek(11)!=0)return false;
    while(bits.peek(8)==0)bits.skip(8);
    while(bits.peek(1)==0)bits.skip(1);
    bits.skip(1);
    return true;
}
}
void DecodeTiffFax(Bytes encoded,unsigned compression,bool two_dimensional,std::uint32_t width,std::uint32_t height,std::span<std::byte> output){
    const std::size_t row_bytes=(std::size_t(width)+7)/8;
    TiffRequire(width&&height&&output.size()==row_bytes*height,DecodeError::invalid_layout);
    std::fill(output.begin(),output.end(),std::byte{0});
    BitReader bits{encoded};Row reference(width),row(width);
    for(std::uint32_t y=0;y<height;++y){
        row.changes.clear();
        bool one_dimensional=compression!=4;
        if(compression==3){
            const bool eol=read_eol(bits);
            // Two-dimensional Group 3 carries the row's coding in the EOL's tag bit.
            TiffRequire(eol||!two_dimensional,DecodeError::invalid_run);
            if(two_dimensional){one_dimensional=bits.peek(1)!=0;bits.skip(1);}
            // A second EOL starts the return-to-control sequence: rows are missing.
            TiffRequire(!eol||bits.peek(12)!=1,DecodeError::truncated);
        }else if(compression==2)bits.align();
        if(one_dimensional)read_row_1d(bits,width,row);else read_row_2d(bits,width,reference,row);
        paint(row,width,output.subspan(y*row_bytes,row_bytes));
        std::swap(reference,row);
    }
    // Whatever follows the last row (RTC, EOFB, fill) carries no pixels.
}
}
