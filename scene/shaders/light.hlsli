// What a layer does to whatever is below it, for the piece of the scene it is in (pieces.hlsl): a piece is
// a picture whose colour is the light its layers give and whose alpha is how far they cover. Every blend
// leaves of each colour below it a share A and adds light to that; a picture has one alpha for the three
// colours, so it has the least share any of them is left with.
float4 Light(float4 c, float blend) {
    // Multiply: A is the picture's colour, or 1 where it does not reach; the blend state multiplies by it.
    if (blend > 2.5) return float4(saturate(c.rgb + 1 - c.a), saturate(c.a - min(c.r, min(c.g, c.b))));
    // Screen: A is 1 less the light.
    if (blend > 1.5) return float4(c.rgb, max(c.r, max(c.g, c.b)));
    return c;
}
