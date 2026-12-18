#include "codegen/ABI.h"
#include "types/TypeQueries.h"

#include "support/TestAssert.h"
#include <iostream>
#include <memory>

using namespace cc::types;
using namespace cc::codegen;

static void testContextIsolation()
{
    TypeContext ctxA;
    TypeContext ctxB;

    auto s = std::make_shared<StructType>("S.0");
    CC_CHECK(!isComplete(s, ctxA));
    CC_CHECK(!isComplete(s, ctxB));

    // Define S.0 in ctxA as { int x; } (4 bytes, align 4).
    StructLayout layoutA;
    layoutA.size = 4;
    layoutA.alignment = 4;
    layoutA.members.push_back({"x", IntType::getInstance(), 0});
    ctxA.defineStructLayout("S.0", layoutA);

    CC_CHECK(isComplete(s, ctxA));
    CC_CHECK(!isComplete(s, ctxB));
    CC_CHECK(sizeOfType(s, ctxA) == 4);
    CC_CHECK(typeAlignOf(s, ctxA) == 4);
    CC_CHECK(sizeOfType(s, ctxB) == 0);

    // Define S.0 independently in ctxB as { double d; long y; } (16 bytes, align 8).
    StructLayout layoutB;
    layoutB.size = 16;
    layoutB.alignment = 8;
    layoutB.members.push_back({"d", DoubleType::getInstance(), 0});
    layoutB.members.push_back({"y", LongType::getInstance(), 8});
    ctxB.defineStructLayout("S.0", layoutB);

    CC_CHECK(isComplete(s, ctxB));
    CC_CHECK(sizeOfType(s, ctxA) == 4);
    CC_CHECK(sizeOfType(s, ctxB) == 16);
    CC_CHECK(typeAlignOf(s, ctxA) == 4);
    CC_CHECK(typeAlignOf(s, ctxB) == 8);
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
    CC_CHECK(!mixedAbi.inMemory);
    CC_CHECK(mixedAbi.size == 16);
    CC_CHECK(mixedAbi.align == 8);
    CC_CHECK(mixedAbi.classes.size() == 2);
    CC_CHECK(mixedAbi.classes[0] == Eightbyte::SSE);
    CC_CHECK(mixedAbi.classes[1] == Eightbyte::Integer);

    // 24-byte struct -> MEMORY
    StructLayout big;
    big.size = 24;
    big.alignment = 8;
    big.members.push_back({"a", LongType::getInstance(), 0});
    big.members.push_back({"b", LongType::getInstance(), 8});
    big.members.push_back({"c", LongType::getInstance(), 16});
    ctx.defineStructLayout("Big.0", big);

    const StructABI bigAbi = classifyStruct("Big.0", ctx);
    CC_CHECK(bigAbi.inMemory);
    CC_CHECK(bigAbi.classes.empty());

    // SysV standalone array alignment: arrays >= 16 bytes promote to 16;
    // smaller arrays and structs keep their natural alignment.
    SysVx86_64ABI sysV;
    auto arr20 = std::make_shared<ArrayType>(IntType::getInstance(), 5);
    CC_CHECK(sizeOfType(arr20, ctx) == 20);
    CC_CHECK(typeAlignOf(arr20, ctx) == 4);
    CC_CHECK(sysV.objectAlign(20, 4, /*isArray=*/true) == 16);
    CC_CHECK(sysV.objectAlign(12, 4, /*isArray=*/true) == 4);
    CC_CHECK(sysV.objectAlign(20, 4, /*isArray=*/false) == 4);
}

int main()
{
    testContextIsolation();
    testSysVClassificationAndAlign();
    std::cout << "test_type_context: all assertions passed\n";
    return 0;
}
