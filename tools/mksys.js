// mksys.js - pack a folder of CyborgOS's files into the image a vCPC inside cnode reads them from.
//   node tools/mksys.js <CYBORGOS folder> <image> [--add <file> ...]
// --add <file>: one more file put beside CyborgOS's own, at the top of the image's folder
// (cnode's own commands: build/cyb/NODE.CYB). CyborgOS's folder itself is only read.
// <CYBORGOS folder>: cyborg-os's build/next/CYBORGOS (KERNEL.CYB, the commands, C/, HELP/ ...).
// <image>: the file to write (build/sys.img). The files appear inside a vCPC under /sys, so
// a vCPC is started with --sys /sys --sys /sys/C.
// The image: "CNODEFS1", the number of entries, the image's length (32 bit, low byte first),
// then one 128 byte entry for each folder and file - where its content is in the image, its
// length, its time (seconds since 1970), 1 for a folder, and its path (/ between the parts,
// 111 characters at most) - and then the contents, each starting on a 16 byte boundary.
// The hypervisor maps the image read-only into every vCPC; src/vcpc/cnode/cnlib.c reads it.
// (c) 2026 Cyborg Unicorn Pty Ltd - MIT License
'use strict';
var fs = require('fs');
var path = require('path');

function walk(strDir_a, strName_a, arrOut_a)
{
	var arrNames = fs.readdirSync(strDir_a).sort();
	var intI;
	var strFull;
	var objStat;

	for (intI = 0; intI < arrNames.length; intI++)
	{
		strFull = path.join(strDir_a, arrNames[intI]);
		objStat = fs.statSync(strFull);
		if (objStat.isDirectory())
		{
			arrOut_a.push({ strPath: strName_a + '/' + arrNames[intI], blnFolder: true, intTime: Math.floor(objStat.mtimeMs / 1000), bufData: null });
			walk(strFull, strName_a + '/' + arrNames[intI], arrOut_a);
		}
		else if (objStat.isFile())
		{
			arrOut_a.push({ strPath: strName_a + '/' + arrNames[intI], blnFolder: false, intTime: Math.floor(objStat.mtimeMs / 1000), bufData: fs.readFileSync(strFull) });
		}
	}
}

function main()
{
	var arrArgs = process.argv.slice(2);
	var strName = 'sys';
	var arrEntries = [];
	var arrParts = [];
	var intAt;
	var intI;
	var intSkipped = 0;
	var bufHead;
	var bufEntry;
	var bufPad;
	var objEntry;
	var intResult = 0;

	if (arrArgs.length < 2)
	{
		console.error('usage: node tools/mksys.js <CYBORGOS folder> <image> [--add <file> ...]');
		intResult = 1;
	}
	else if (!fs.existsSync(path.join(arrArgs[0], 'KERNEL.CYB')))
	{
		console.error('no KERNEL.CYB in ' + arrArgs[0]);
		intResult = 1;
	}
	else
	{
		arrEntries.push({ strPath: strName, blnFolder: true, intTime: Math.floor(fs.statSync(arrArgs[0]).mtimeMs / 1000), bufData: null });
		walk(arrArgs[0], strName, arrEntries);
		for (intI = 2; intI < arrArgs.length; intI++)
		{
			if (arrArgs[intI] === '--add' && intI + 1 < arrArgs.length)
			{
				intI += 1;
				// (its time is the CYBORGOS folder's, so the same input always makes the same image)
				arrEntries.push({ strPath: strName + '/' + path.basename(arrArgs[intI]).toUpperCase(), blnFolder: false, intTime: arrEntries[0].intTime, bufData: fs.readFileSync(arrArgs[intI]) });
			}
		}
		arrEntries = arrEntries.filter(function (objEntry_a)
		{
			var blnKeep = Buffer.byteLength(objEntry_a.strPath) <= 111;
			if (!blnKeep)
			{
				intSkipped += 1;
				console.error('left out (path over 111 characters): ' + objEntry_a.strPath);
			}
			return blnKeep;
		});

		intAt = 16 + (arrEntries.length * 128);
		bufHead = Buffer.alloc(intAt);
		bufHead.write('CNODEFS1', 0, 'latin1');
		bufHead.writeUInt32LE(arrEntries.length, 8);
		for (intI = 0; intI < arrEntries.length; intI++)
		{
			objEntry = arrEntries[intI];
			bufEntry = bufHead.subarray(16 + (intI * 128), 16 + ((intI + 1) * 128));
			bufEntry.writeUInt32LE(objEntry.blnFolder ? 0 : intAt, 0);
			bufEntry.writeUInt32LE(objEntry.blnFolder ? 0 : objEntry.bufData.length, 4);
			bufEntry.writeUInt32LE(objEntry.intTime >>> 0, 8);
			bufEntry.writeUInt32LE(objEntry.blnFolder ? 1 : 0, 12);
			bufEntry.write(objEntry.strPath, 16, 'utf8');
			if (!objEntry.blnFolder)
			{
				bufPad = Buffer.alloc((16 - (objEntry.bufData.length % 16)) % 16);
				arrParts.push(objEntry.bufData, bufPad);
				intAt += objEntry.bufData.length + bufPad.length;
			}
		}
		bufHead.writeUInt32LE(intAt, 12);
		fs.writeFileSync(arrArgs[1], Buffer.concat([bufHead].concat(arrParts)));
		console.log(arrArgs[1] + ': ' + arrEntries.length + ' entries, ' + intAt + ' bytes' + (intSkipped ? ', ' + intSkipped + ' left out' : ''));
	}

	return intResult;
}

process.exitCode = main();
