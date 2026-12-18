#include "codegen/ABI.h"
#include "types/TypeQueries.h"

#include <cassert>
#include <iostream>
#include <memory>

using namespace cc::types;
using namespace cc::codegen;

static void testContextIsolation()
{
    TypeContext ctxA;
    TypeContext ctxB;

    auto s = std::make_shared<StructType>("S.0");
    assert(!isComplete(s, ctxA));
    assert(!isComplete(s, ctxB));

    // Define S.0 in ctxA as { int x; } (4 bytes, align 4).
    StructLayout layoutA;
    layoutA.size = 4;
    layoutA.alignment = 4;
    layoutA.members.push_back({"x", IntType::getInstance(), 0});
    ctxA.defineStructLayout("S.0", layoutA);

    assert(isComplete(s, ctxA));
    assert(!isComplete(s, ctxB));
    assert(sizeOfType(s, ctxA) == 4);
    assert(typeAlignOf(s, ctxA) == 4);
    assert(sizeOfType(s, ctxB) == 0);

    // Define S.0 independently in ctxB as { double d; long y; } (16 bytes, align 8).
    StructLayout layoutB;
    layoutB.size = 16;
    layoutB.alignment = 8;
    layoutB.members.push_back({"d", DoubleType::getInstance(), 0});
    layoutB.members.push_back({"y", LongType::getInstance(), 8});
    ctxB.defineStructLayout("S.0", layoutB);

    assert(isComplete(s, ctxB));
    assert(sizeOfType(s, ctxA) == 4);
    assert(sizeOfType(s, ctxB) == 16);
    assert(typeAlignOf(s, ctxA) == 4);
    assert(typeAlignOf(s, ctxB) == 8);
}

static void testSysVClassificationAndAlign()
{
    TypeContext ctx;

    // 16-byte mixed struct: { double d; int i; } -> [SSE, Integer]
    StructLayout mixed;
    mixed.size = 16;
    mixed.alignment = 8;
    mixed.members.push_back({"d", DoubleType::getInstance(), 0});
    mixed.members.push_back({"i", IntType::getInstance(), 8});
    ctx.defineStructLayout("Mixed.0", mixed);

    const StructABI mixedAbi = classifyStruct("Mixed.0", ctx);
    assert(!mixedAbi.inMemory);
    assert(mixedAbi.size == 16);
    assert(mixedAbi.align == 8);
    assert(mixedAbi.classes.size() == 2);
    assert(mixedAbi.classes[0] == Eightbyte::SSE);
    assert(mixedAbi.classes[1] == Eightbyte::Integer);

    // 24-byte struct -> MEMORY
    StructLayout big;
    big.size = 24;
    big.alignment = 8;
    big.members.push_back({"a", LongType::getInstance(), 0});
    big.members.push_back({"b", LongType::getInstance(), 8});
    big.members.push_back({"c", LongType::getInstance(), 16});
    ctx.defineStructLayout("Big.0", big);

    const StructABI bigAbi = classifyStruct("Big.0", ctx);
    assert(bigAbi.inMemory);
    assert(bigAbi.classes.empty());

    // SysV standalone array alignment: arrays >= 16 bytes promote to 16;
    // smaller arrays and structs keep their natural alignment.
    SysVx86_64ABI sysV;
    auto arr20 = std::make_shared<ArrayType>(IntType::getInstance(), 5);
    assert(sizeOfType(arr20, ctx) == 20);
    assert(typeAlignOf(arr20, ctx) == 4);
    assert(sysV.objectAlign(20, 4, /*isArray=*/true) == 16);
    assert(sysV.objectAlign(12, 4, /*isArray=*/true) == 4);
    assert(sysV.objectAlign(20, 4, /*isArray=*/false) == 4);
}

int main()
{
    testContextIsolation();
    testSysVClassificationAndAlign();
    std::cout << "test_type_context: all assertions passed\n";
    return 0;
}
