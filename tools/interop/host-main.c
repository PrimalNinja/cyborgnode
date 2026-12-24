/* cnode interop check - host side. Appended to a copy of src/m.c (with M's state pointed at
 * a local variable and the entry stubs removed) so the very same scheme code that runs in
 * ring 1 can be run on the build machine and compared with the JavaScript references.
 * usage: host enc <inner.key> <outer.key> <message> <stored-out> <seed>
 *        host dec <inner.key> <outer.key> <stored> <message-out>
 * "enc" does what M does to one chunk: tamperproof, microBRICS2, BRICS2. "dec" undoes it and
 * fails if the tamperproof check does not verify. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long hostLoad(const char *strPath_a, u8 *byOut_a, long intMax_a)
{
	FILE *objFile = fopen(strPath_a, "rb");
	long  intResult = -1;

	if (objFile != 0)
	{
		intResult = (long)fread(byOut_a, 1, (size_t)intMax_a, objFile);
		fclose(objFile);
	}

	return intResult;
}

int main(int intArgc_a, char **arrArgv_a)
{
	static u8 byInner[KEY_BYTES];
	static u8 byOuter[KEY_BYTES];
	static u8 byIn[8192];
	static u8 byPlain[CHUNK_PLAIN];
	static u8 byTmp[INNER_MAX];
	static u8 byOut[8192];
	u8        byHash[TAMPER_BYTES];
	FILE     *objFile;
	long      intIn;
	int       intOut = -1;
	int       intInnerLen;
	u32       intLen;
	int       intResult = 1;

	if (intArgc_a >= 6)
	{
		g_objHost.intRng = 0x9E3779B97F4A7C15ULL;
		if (intArgc_a >= 7)
		{
			g_objHost.intRng ^= (u64)strtoul(arrArgv_a[6], 0, 10) * 0x100000001B3ULL;
		}
		if ((hostLoad(arrArgv_a[2], byInner, KEY_BYTES) == (long)KEY_BYTES)
			&& (hostLoad(arrArgv_a[3], byOuter, KEY_BYTES) == (long)KEY_BYTES))
		{
			intIn = hostLoad(arrArgv_a[4], byIn, sizeof(byIn));
			if (strcmp(arrArgv_a[1], "enc") == 0)
			{
				if ((intIn >= 0) && (intIn <= (long)CHUNK_DATA))
				{
					tamperHash(byIn, (u32)intIn, byPlain);
					memcpy(&byPlain[TAMPER_BYTES], byIn, (size_t)intIn);
					intInnerLen = layerEncode(&g_objMicro, byInner, byPlain, TAMPER_BYTES + (u32)intIn, byTmp, sizeof(byTmp));
					if (intInnerLen > 0)
					{
						intOut = layerEncode(&g_objBrics, byOuter, byTmp, (u32)intInnerLen, byOut, OUTER_MAX);
					}
				}
			}
			else if (intIn >= 0)
			{
				intLen = layerDecode(&g_objBrics, byOuter, byIn, (u32)intIn, byTmp, sizeof(byTmp));
				intLen = layerDecode(&g_objMicro, byInner, byTmp, intLen, byPlain, sizeof(byPlain));
				if (intLen >= TAMPER_BYTES)
				{
					tamperHash(&byPlain[TAMPER_BYTES], intLen - TAMPER_BYTES, byHash);
					if (memcmp(byHash, byPlain, TAMPER_BYTES) == 0)
					{
						memcpy(byOut, &byPlain[TAMPER_BYTES], intLen - TAMPER_BYTES);
						intOut = (int)(intLen - TAMPER_BYTES);
					}
				}
			}
			if (intOut >= 0)
			{
				objFile = fopen(arrArgv_a[5], "wb");
				if (objFile != 0)
				{
					fwrite(byOut, 1, (size_t)intOut, objFile);
					fclose(objFile);
					intResult = 0;
				}
			}
		}
	}

	return intResult;
}
